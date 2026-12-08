#include "InstallTaskRunner.h"

#if BOBO_INSTALL_TASK

#include <I18n.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>
#include <bobo/net.h>
#include <bobo/os.h>
#include <bobo/storage.h>
#include <bobo/time.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "AppInUse.h"
#include "AppRegistry.h"
#include "AppStore.h"
#include "BoBoVersion.h"
#include "activities/Activity.h"  // ActivityManager needs Activity complete
#include "activities/RenderLock.h"
#include "activities/apps/AppStoreSession.h"
#include "activities/weread/WeReadSession.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/BoBoCloud.h"

namespace apps::installtask {
namespace {

constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS, like the store's worker
constexpr uint32_t kWifiWaitMs = 15000;
// Behind the store's own request (or a worker that found no memory): tried again this much later.
constexpr uint32_t kBusyRetryMs = 20000;
constexpr uint32_t kNoticeMs = 3000;
constexpr size_t kMaxMarks = 16;
constexpr uint32_t kMarksSaveDelayMs = 2000;
constexpr size_t kMaxLabelBytes = 36;  // the notice is one line

std::mutex mutex;  // queue, marks
Queue queue;
std::vector<std::string> marks;  // 新, oldest first
bool marksDirty = false;
uint32_t marksDirtyAt = 0;
std::atomic<bool> marksRead{false};

// The one job: written by startNext() before its worker starts, read back once `done` is set.
struct Job {
  Queue::Entry entry;
  bool report = false;     // only the report of a decided entry
  bool busy = false;       // the store's worker was running: nothing was tried
  bool reported = false;
  bool installed = false;  // files went in: the notice and the 新 mark follow
  bool updated = false;
  std::string version;  // the version that went in (the catalog's, maybe newer than the task asked for)
  std::string note;
  Failure failure = Failure::None;
  std::string result;
  std::string label;  // the app's name in the UI language, for the notice
};
Job job;
std::atomic<bool> running{false};  // main loop only
std::atomic<bool> done{false};

// Main loop only: the notice waiting for a page that may show it. An install's is kept in parts and
// fitted to the popup when shown (fitNotice: the note gives way first, the version never).
struct Notice {
  std::string text;  // a failure's line
  bool installed = false;
  bool updated = false;
  std::string label, version, note;
  bool empty() const { return text.empty() && !installed; }
};
Notice notice;
uint32_t noticeAt = 0;

// The install's line with this name and note ("" = none, and no separator).
std::string installLine(const Notice& n, const std::string& label, const std::string& note) {
  char text[400];
  if (n.updated && !n.version.empty()) {
    if (note.empty())
      snprintf(text, sizeof(text), tr(STR_STORE_AUTO_UPDATED_TO_FMT), label.c_str(), n.version.c_str());
    else
      snprintf(text, sizeof(text), tr(STR_STORE_AUTO_UPDATED_NOTE_FMT), label.c_str(), n.version.c_str(),
               note.c_str());
    return text;
  }
  snprintf(text, sizeof(text), n.updated ? tr(STR_STORE_AUTO_UPDATED_FMT) : tr(STR_STORE_AUTO_DONE_FMT),
           label.c_str());
  std::string line = text;
  if (!note.empty()) line += " · " + note;
  return line;
}

std::string marksPath() { return std::string(sdpaths::kStoreDir) + "/new_apps.json"; }

// At most maxBytes, cut on a UTF-8 character boundary.
std::string fit(const std::string& text, const size_t maxBytes) {
  size_t len = std::min(text.size(), maxBytes);
  while (len > 0 && len < text.size() && (static_cast<uint8_t>(text[len]) & 0xC0) == 0x80) --len;
  return text.substr(0, len);
}

// Under the mutex.
void setMark(const std::string& id, const bool on) {
  const auto it = std::find(marks.begin(), marks.end(), id);
  if ((it != marks.end()) == on) return;
  if (!on) {
    marks.erase(it);
  } else {
    if (marks.size() >= kMaxMarks) marks.erase(marks.begin());
    marks.push_back(id);
  }
  marksDirty = true;
  marksDirtyAt = bobo::time::millis();
}

// Main loop: the marks file once, read outside the mutex (the check-in's accept() takes it).
void readMarks() {
  if (marksRead.exchange(true)) return;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(marksPath().c_str(), doc)) return;
  std::lock_guard<std::mutex> lock(mutex);
  size_t at = 0;  // the file's marks are older than any set since the boot
  for (JsonVariantConst v : doc["ids"].as<JsonArrayConst>()) {
    const char* id = v | "";
    if (!validId(id) || marks.size() >= kMaxMarks || std::find(marks.begin(), marks.end(), id) != marks.end()) continue;
    marks.emplace(marks.begin() + static_cast<std::ptrdiff_t>(at++), id);
  }
}

void saveMarks() {
  JsonDocument doc;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!marksDirty || bobo::time::millis() - marksDirtyAt < kMarksSaveDelayMs) return;
    marksDirty = false;
    JsonArray ids = doc["ids"].to<JsonArray>();
    for (const auto& id : marks) ids.add(id);
  }
  bobo::storage::ensureDirectoryExists(sdpaths::kStoreDir);
  if (!PersistableStoreBase::writeDocToFile(marksPath().c_str(), doc)) LOG_ERR("APPS", "install_app: marks not saved");
}

const char* reason(const Failure f) {
  switch (f) {
    case Failure::NotFound:
    case Failure::VersionMissing:
      return tr(STR_STORE_AUTO_NOT_FOUND);
    case Failure::FirmwareTooOld:
      return tr(STR_STORE_AUTO_FW_OLD);
    case Failure::ApiTooNew:
      return tr(STR_STORE_AUTO_API_NEW);
    case Failure::NoSpace:
      return tr(STR_STORE_AUTO_NO_SPACE);
    case Failure::NoAccount:
      return tr(STR_STORE_AUTO_NO_ACCOUNT);
    case Failure::NoWifi:
      return tr(STR_STORE_AUTO_NO_WIFI);
    case Failure::Download:
    case Failure::None:
      break;
  }
  return tr(STR_STORE_AUTO_DOWNLOAD);
}

// Worker: the install of job.entry. Leaves job.failure None with job.result set when the app is
// there (job.installed when this put it there).
void runInstall(Job& j) {
  const InstallTask& t = j.entry.task;
  const uint32_t readerGeneration = readerInstallGeneration();
  AppInfo local;
  const bool have = readInstalled(t.storeId(), local);
  // Concrete request already satisfied: no catalog, no files, no notice or new mark.
  if (have && installedAtLeast(local.version, t.version)) {
    j.result = doneText(Done::Already, local.label(), local.version, t.version);
    return;
  }
  if (AppInUse::active(t.storeId())) {
    j.busy = true;  // wait without consuming a failed install attempt
    return;
  }
  if (!bobocloud::status().bound) {
    j.failure = Failure::NoAccount;
    return;
  }
  // Every "mine" entry, also those for a newer API or build: the failure says which.
  StoreListing listing;
  std::string error;
  if (!fetchCatalog(listing, error, /*allMine=*/true)) {
    j.failure = bobo::net::online() ? Failure::Download : Failure::NoWifi;
    return;
  }
  const auto mine = std::find_if(listing.mine.begin(), listing.mine.end(),
                                 [&](const StoreApp& app) { return app.id == t.storeId().c_str(); });
  Candidate c;
  c.found = mine != listing.mine.end();
  if (c.found) {
    c.versionOrder = t.version.empty() ? 0 : compareVersions(mine->version.c_str(), t.version.c_str());
    if (have && c.versionOrder >= 0 && installedAtLeast(local.version, mine->version.c_str())) {
      j.result = doneText(Done::Already, local.label(), local.version, t.version);
      return;
    }
    c.minFirmwareBuild = mine->minFirmwareBuild;
    c.api = mine->api;
    c.size = mine->size;
  }
  j.failure = check(c, kApiLevel, BOBO_FIRMWARE_BUILD, kUnknownFree);
  if (j.failure != Failure::None) {
    LOG_INF("APPS", "install_app %s: %s (%u mine, %u skipped)", t.storeId().c_str(), failureText(j.failure),
            static_cast<unsigned>(listing.mine.size()), static_cast<unsigned>(listing.mineSkipped));
    return;
  }
  const std::string name(mine->name.empty() ? t.name : std::string(mine->name.c_str()));
  const std::string version(mine->version.c_str());
  // The account's upload of the very version the store publishes is that store app
  // (AppStoreSession::start): installed as such, without the 我的应用 marker.
  const StoreApp* app = &*mine;
  for (const auto& published : listing.apps)
    if (published.id == mine->id && published.version == mine->version) app = &published;
  if (!install(*app, {}, error, readerGeneration, &j.busy)) {
    if (j.busy) return;
    // The card's free space (a FAT scan) only once the files did not go in; 0 = unknown.
    const uint64_t free = bobo::storage::freeBytes();
    j.failure = check(c, kApiLevel, BOBO_FIRMWARE_BUILD, free ? free : kUnknownFree) == Failure::NoSpace
                    ? Failure::NoSpace
                    : Failure::Download;
    return;
  }
  j.installed = true;
  j.label = app->label();
  j.updated = have;
  j.version = version;
  j.note = releaseNote(t, version, mine->changelog.c_str());
  j.result = doneText(have ? Done::Updated : Done::Installed, name, version, t.version, j.note);
}

void worker(void*) {
  Job& j = job;
  if (j.report) {
    j.reported = bobocloud::reportTask(j.entry.task.taskId.c_str(), j.entry.ok, j.entry.result.c_str());
  } else {
    // One store request at a time (AppStoreSession::workerLock): two installs of one app share its
    // staging folder. Behind the store's own request this job waits for a later pass.
    std::unique_lock<std::mutex> one(AppStoreSession::workerLock(), std::try_to_lock);
    if (!one.owns_lock()) {
      j.busy = true;
    } else {
      bobo::net::Lease wifi;
      if (wifi.wait(kWifiWaitMs))
        runInstall(j);
      else
        j.failure = Failure::NoWifi;
    }
  }
  // The lease and the store's lock are gone here: task_exit() never runs destructors.
  bobo::net::endJob();
  done.store(true);
  bobo::os::task_exit();
}

// Main loop: a finished job into the queue, and its notice.
void finish() {
  running.store(false);
  const uint32_t now = bobo::time::millis();
  const std::string& id = job.entry.task.taskId;
  std::lock_guard<std::mutex> lock(mutex);
  if (job.report) {
    queue.reportEnded(id, job.reported, now);
    LOG_INF("APPS", "install_app %s: %s", id.c_str(), job.reported ? "reported" : "report failed, later");
    return;
  }
  if (job.busy) {
    queue.postpone(id, now, kBusyRetryMs);
    return;
  }
  const Queue::Outcome outcome = queue.installEnded(id, job.failure, job.result, now);
  LOG_INF("APPS", "install_app %s (%s %s): %s", id.c_str(), job.entry.task.appId.c_str(),
          job.entry.task.version.c_str(),
          outcome == Queue::Outcome::Retry ? failureText(job.failure) : job.failure == Failure::None ? "done" : "failed");
  if (outcome == Queue::Outcome::Done && job.installed) {
    if (!job.updated) setMark(job.entry.task.storeId(), true);
    notice = Notice{};
    notice.installed = true;
    notice.updated = job.updated;
    notice.label = fit(job.label, kMaxLabelBytes);
    notice.version = job.version;
    notice.note = job.note;
  } else if (outcome == Queue::Outcome::Failed) {
    char text[160];
    snprintf(text, sizeof(text), tr(STR_STORE_AUTO_FAILED_FMT), reason(job.failure));
    notice = Notice{};
    notice.text = text;
  }
}

// Main loop: the next due install or report, while the network is up anyway.
void startNext() {
  // Not for this alone does the radio come up; the 微信读书 app has the network to itself.
  if (!bobo::net::online() || WeReadSession::active()) return;
  const uint32_t now = bobo::time::millis();
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!queue.next(now)) return;
  }
  // One background network job at a time; behind another the radio's window stays open.
  if (!bobo::net::tryJob(kWorkerStack)) {
    bobo::net::keepWindow();
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mutex);
    const Queue::Entry* next = queue.next(now);
    if (!next) {
      bobo::net::endJob();
      return;
    }
    job = Job{};
    job.entry = *next;
  }
  job.report = job.entry.decided;
  done.store(false);
  running.store(true);
  if (bobo::os::spawn({"install_app", kWorkerStack, 1, bobo::os::Core::Background}, worker, nullptr)) return;
  LOG_ERR("APPS", "install_app: cannot start the worker");
  running.store(false);
  bobo::net::endJob();
  std::lock_guard<std::mutex> lock(mutex);
  queue.postpone(job.entry.task.taskId, now, kBusyRetryMs);
}

// Main loop: the waiting notice, on Home or a main tab only (never over a book or a page in use).
void showNotice(GfxRenderer& renderer) {
  if (noticeAt && bobo::time::millis() - noticeAt >= kNoticeMs) {
    noticeAt = 0;
    activityManager.requestUpdate();  // repaint the screen under the notice
  }
  if (notice.empty() || noticeAt || !activityManager.canShowSystemPrompt()) return;
  {
    RenderLock lock;
    const auto& metrics = UITheme::getInstance().getMetrics();
    const int width = renderer.getScreenWidth() - 2 * (metrics.contentSidePadding + metrics.popupMarginX);
    std::string line = notice.text;
    if (notice.installed) {
      const auto measure = [&](const std::string& t) {
        return renderer.getTextWidth(UI_12_FONT_ID, t.c_str(), EpdFontFamily::BOLD);
      };
      const auto compose = [&](const std::string& label, const std::string& note) {
        return installLine(notice, label, note);
      };
      line = fitNotice(compose, notice.label, notice.note, measure, std::max(1, width));
    }
    const auto text = renderer.truncatedText(UI_12_FONT_ID, line.c_str(), std::max(1, width), EpdFontFamily::BOLD);
    GUI.drawPopup(renderer, text.c_str());
  }
  notice = Notice{};
  noticeAt = bobo::time::millis() | 1;
}

}  // namespace

Accept accept(JsonVariantConst task) {
  InstallTask t;
  if (!parse(task, t)) {
    LOG_ERR("APPS", "install_app %s: bad payload", task["id"] | "");
    return Accept::Invalid;
  }
  Queue::Offer offer;
  {
    std::lock_guard<std::mutex> lock(mutex);
    offer = queue.offer(t);
  }
  if (offer == Queue::Offer::Queued)
    LOG_INF("APPS", "install_app %s: %s %s queued", t.taskId.c_str(), t.appId.c_str(), t.version.c_str());
  else if (offer == Queue::Offer::Full)
    LOG_INF("APPS", "install_app %s: queue full, left for a later check-in", t.taskId.c_str());
  return Accept::Taken;
}

void tick(GfxRenderer& renderer) {
  readMarks();
  saveMarks();
  if (running.load() && done.load()) finish();
  showNotice(renderer);
  if (!running.load()) startNext();
}

bool isNew(const char* id) {
  if (!id || !*id) return false;
  std::lock_guard<std::mutex> lock(mutex);
  return std::find(marks.begin(), marks.end(), id) != marks.end();
}

void opened(const char* id) {
  if (!id || !*id) return;
  readMarks();
  std::lock_guard<std::mutex> lock(mutex);
  setMark(id, false);
}

}  // namespace apps::installtask

#endif  // BOBO_INSTALL_TASK
