#include "WeReadStreamer.h"
#include "apps/WeReadInstall.h"
#include <bobo/time.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadClient.h>
#include <WeReadStore.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadCommunityStore.h"
#include "activities/weread/WeReadShelfActivity.h"
#include <bobo/sys.h>
namespace WeReadStreamer {
namespace {
std::mutex control;
bobo::os::TaskHandle task = nullptr;
struct Request {
  char book[64] = {};
  uint32_t chapter = 0, total = 0;
  bool pending = false, oneShot = false;
};
Request next;
char activeBook[64] = {};
std::atomic<bool> stopping{false}, running{false};
std::atomic<bool> transferring{false};
std::atomic<uint32_t> transferFirst{0}, transferLast{0};
std::atomic<uint32_t> current{0}, total{0}, lastInput{0};
std::atomic<int> failed{-1};
std::atomic<bool> failedPaid{false};  // that failure was a 402: chapters the account may not read
bool oneShot = false;
std::atomic<bool> fullBook{false};
char temporaryBook[64] = {};
uint32_t scanCursor = 0;
std::string planPath(const char* id) { return WeReadStore::bookDirectory(id) + "/download.pending"; }
std::string declinedPath(const char* id) { return WeReadStore::bookDirectory(id) + "/download.off"; }
std::string cursorPath() { return WeReadStore::bookDirectory(activeBook) + "/download.scan.v2"; }
void restoreCursor() {
  scanCursor = 0;
  const auto path = cursorPath();
  if (!bobo::storage::exists(path.c_str())) return;
  bobo::storage::File file;
  uint32_t checkpoint[2] = {};
  if (bobo::storage::openFileForRead("WRS", path, file) && file.read(checkpoint, sizeof(checkpoint)) == sizeof(checkpoint) &&
      checkpoint[0] == total.load() && checkpoint[1] < total.load()) {
    scanCursor = checkpoint[1];
    LOG_INF("WRS", "Resume download scan at chapter %u", scanCursor);
  }
}
void saveCursor() {
  const auto path = cursorPath();
  const uint32_t checkpoint[2] = {total.load(), scanCursor};
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("WRS", path + ".part", file) ||
      file.write(checkpoint, sizeof(checkpoint)) != sizeof(checkpoint))
    return;
  file.flush();
  file.close();
  WeReadStore::atomicReplace(path + ".part", path);
}
bool cached(uint32_t chapter) { return WeReadStore::isPrivateChapterDownloaded(activeBook, chapter); }
constexpr uint32_t LOOK_AHEAD = 3;

bool allowed() {
  return weread::installed() && !stopping.load() && (oneShot || SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE);
}
int missing(bool& allCached) {
  allCached = false;
  if (!allowed() || current.load() >= total.load()) return -1;
  const uint32_t first = current.load();
  const uint32_t end = oneShot && !fullBook.load() ? first : std::min(first + LOOK_AHEAD, total.load() - 1);
  for (uint32_t i = first; i <= end; ++i) {
    if (static_cast<int>(i) == failed.load()) continue;
    if (!cached(i)) return static_cast<int>(i);
  }
  if (fullBook.load()) {
    for (uint32_t n = 0; n < total.load(); ++n) {
      const uint32_t index = (scanCursor + n) % total.load();
      if (!cached(index)) {
        scanCursor = index;
        return static_cast<int>(index);
      }
    }
    allCached = true;
  }
  return -1;
}
void finishDownload() {
  if (!allowed() || !WeReadStore::markBookComplete(activeBook, total.load(), true)) return;
  bool extrasComplete = true;
  const auto choice = WeReadCommunity::downloadChoice(activeBook);
  if (choice != WeReadCommunity::Download::TextOnly && allowed()) {
    auto& worker = WeReadBackground::instance();
    const auto began = bobo::time::millis();
    while (worker.busy() && allowed() && bobo::time::millis() - began < 30000) bobo::os::sleep_ms(50);
    WeReadBackground::CommunityRequest request;
    request.allChapters = true;
    request.includeThoughts = choice == WeReadCommunity::Download::HighlightsAndThoughts;
    extrasComplete = false;
    if (allowed() && worker.startCommunity(WeReadBackground::Job::Highlights, activeBook, request, oneShot)) {
      const auto generation = worker.generation();
      while (allowed() && worker.busy() && worker.generation() == generation) bobo::os::sleep_ms(50);
      if (!allowed())
        worker.cancel(generation);
      else if (worker.generation() == generation && worker.ready())
        extrasComplete = worker.takeResult();
    }
  }
  if (extrasComplete) bobo::storage::remove(planPath(activeBook).c_str());
  fullBook.store(false);
  WeReadShelfActivity::markDirty();
  LOG_INF("WRS", "Private offline book complete: book=%s chapters=%u", activeBook, total.load());
}
void run() {
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(control);
      if (!next.pending) {
        running.store(false);
        task = nullptr;
        break;
      }
      snprintf(activeBook, sizeof(activeBook), "%s", next.book);
      current.store(next.chapter);
      total.store(next.total);
      oneShot = next.oneShot;
      fullBook.store(bobo::storage::exists(planPath(activeBook).c_str()));
      if (fullBook.load())
        restoreCursor();
      else
        scanCursor = 0;
      next.pending = false;
      stopping.store(false);
      failed.store(-1);
    }
    int single = -1;  // a chapter to fetch alone: its batch was refused as paid
    while (allowed()) {
      // net: a voice chat has the radio and the RAM to itself (NetworkStartup::Exclusive):
      // no chapter download meanwhile.
      if (WeReadBackground::instance().busy() || bobo::net::exclusive()) {
        bobo::os::sleep_ms(50);
        continue;
      }
      bool allCached = false;
      const int first = missing(allCached);
      if (!allowed()) break;
      if (first < 0) {
        if (fullBook.load() && allCached) finishDownload();
        if (oneShot) break;
        bobo::os::notify_take(true, bobo::os::ms(1000));
        continue;
      }
      // A required chapter starts immediately; speculative work yields to input.
      if (static_cast<uint32_t>(first) != current.load() &&
          (bobo::time::millis() - lastInput.load() < 700 || WeReadBackground::instance().busy() || bobo::sys::free_heap() < 64 * 1024 ||
           bobo::sys::max_alloc_heap() < 24 * 1024)) {
        bobo::os::sleep_ms(100);
        continue;
      }
      uint32_t last = first;
      const uint32_t batch = fullBook.load() && bobo::time::millis() - lastInput.load() >= 1500 ? 12 : 3;
      const bool alone = single == first;
      single = -1;
      const uint32_t end = (oneShot && !fullBook.load()) || alone
                               ? first
                               : std::min(static_cast<uint32_t>(first) + batch - 1, total.load() - 1);
      while (last < end && !cached(last + 1)) ++last;
      const auto attemptedCurrent = current.load();
      bool success = false, paid = false;
      // The radio comes up for this batch only (not for the wait after a failure); the open
      // book's chapters are the user's need.
      if (bobo::net::Lease wifi(true, /*user=*/true); allowed() && wifi.wait(10000, &stopping) && allowed()) {
        bobo::net::Transfer transfer;
        transferFirst.store(first);
        transferLast.store(last);
        transferring.store(true);
        auto operation = makeUniqueNoThrow<WeReadClient::Operation>();
        LOG_INF("WRS", "Native chapter batch %d-%u", first, last);
        if (operation && operation->beginStream(activeBook, first, last)) {
          while (allowed() && operation->active()) {
            const auto event = operation->step();
            if (event == WeReadClient::Operation::Event::QrReady) {
              operation->cancel();
              break;
            }
            if (event == WeReadClient::Operation::Event::Complete) {
              success = true;
              break;
            }
            if (event == WeReadClient::Operation::Event::Failed || event == WeReadClient::Operation::Event::Cancelled)
              break;
            bobo::os::sleep_ms(10);
          }
          if (operation->active()) operation->cancel();
          if (!success) LOG_ERR("WRS", "Native chapter batch failed: %u", unsigned(operation->error()));
          paid = !success && operation->error() == WeReadClient::Error::PaymentRequired;
        }
        transferring.store(false);
      }
      if (success && fullBook.load() && static_cast<uint32_t>(first) == scanCursor) {
        scanCursor = last + 1;
        saveCursor();
      }
      // A batch is refused whole when one of its chapters is paid: the first chapter
      // alone then decides what the reader shows.
      if (paid && last > static_cast<uint32_t>(first)) {
        single = first;
        continue;
      }
      if (!success) {
        failedPaid.store(paid);
        failed.store(first);
      }
      if (oneShot && (!fullBook.load() || !success)) break;
      while (!success && allowed() && failed.load() == first && current.load() == attemptedCurrent)
        bobo::os::notify_take(true, bobo::os::ms(1000));
    }
    if (oneShot) {
      std::lock_guard<std::mutex> lock(control);
      if (!next.pending && !strcmp(temporaryBook, activeBook)) temporaryBook[0] = 0;
    }
  }
  bobo::os::task_exit();
}
}  // namespace
bool networkBusy() { return transferring.load(); }
bool workerRunning() { return running.load(); }
Transfer transfer() {
  return {transferring.load(), fullBook.load(), transferFirst.load(), transferLast.load(), total.load()};
}
void notifyInteraction() { lastInput.store(bobo::time::millis()); }
void start(const char* bookId, uint32_t chapter, uint32_t chapterCount, bool temporaryConnection) {
  if (!weread::installed() || !bookId || !bookId[0] || !chapterCount) return;
  std::lock_guard<std::mutex> lock(control);
  if (running.load() && !stopping.load() && !strcmp(activeBook, bookId) && oneShot == temporaryConnection) {
    current.store(chapter);
    failed.store(-1);
    lastInput.store(bobo::time::millis());
    if (task) bobo::os::notify_give(task);
    return;
  }
  snprintf(next.book, sizeof(next.book), "%s", bookId);
  next.chapter = chapter;
  next.total = chapterCount;
  next.oneShot = temporaryConnection;
  next.pending = true;
  stopping.store(true);
  if (running.load()) {
    if (task) bobo::os::notify_give(task);
    return;
  }
  running.store(true);
  if (!bobo::os::spawn({"WeReadStream", 12288, 1, bobo::os::Core::Background}, [](void*) { run(); }, nullptr, &task)) {
    running.store(false);
    task = nullptr;
    next.pending = false;
    LOG_ERR("WRS", "Cannot start native prefetch task");
  }
}
void notifyUserChapter(uint32_t chapter) {
  if (current.exchange(chapter) != chapter) failed.store(-1);
  lastInput.store(bobo::time::millis());
  std::lock_guard<std::mutex> lock(control);
  if (task) bobo::os::notify_give(task);
}
bool requestWholeBook(const char* id, bool temporaryConnection) {
  if (!weread::installed() || !id || !*id || strlen(id) >= sizeof(temporaryBook)) return false;
  const auto path = planPath(id);
  bobo::storage::remove(declinedPath(id).c_str());
  if (!bobo::storage::ensureDirectoryExists(WeReadStore::bookDirectory(id).c_str()) ||
      (!bobo::storage::exists(path.c_str()) && !bobo::storage::writeFile(path.c_str(), String("1"))))
    return false;
  std::lock_guard<std::mutex> lock(control);
  snprintf(temporaryBook, sizeof(temporaryBook), "%s", temporaryConnection ? id : "");
  if (running.load() && !strcmp(activeBook, id)) {
    fullBook.store(true);
    failed.store(-1);
    if (task) bobo::os::notify_give(task);
  }
  return true;
}
void cancelWholeBook(const char* id) {
  if (!id || !*id) return;
  bobo::storage::remove(planPath(id).c_str());
  bobo::storage::writeFile(declinedPath(id).c_str(), String("1"));
  std::lock_guard<std::mutex> lock(control);
  if (!strcmp(activeBook, id)) fullBook.store(false);
}
bool wholeBookPlanned(const char* id) { return id && *id && bobo::storage::exists(planPath(id).c_str()); }
bool wholeBookDeclined(const char* id) { return id && *id && bobo::storage::exists(declinedPath(id).c_str()); }
void resumeDownload() {
  if (!weread::installed()) return;
  char book[64] = {};
  uint32_t chapter = 0, count = 0;
  {
    std::lock_guard<std::mutex> lock(control);
    if (!*activeBook || !bobo::storage::exists(planPath(activeBook).c_str())) return;
    snprintf(book, sizeof(book), "%s", activeBook);
    chapter = current.load();
    count = total.load();
  }
  start(book, chapter, count);
}
bool temporaryDownload(const char* id) {
  std::lock_guard<std::mutex> lock(control);
  return id && *id && !strcmp(temporaryBook, id);
}
void stop(bool force) {
  std::lock_guard<std::mutex> lock(control);
  if (!force && running.load() && fullBook.load() &&
      (oneShot || SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE))
    return;
  if (force) temporaryBook[0] = 0;
  next.pending = false;
  stopping.store(true);
  if (task) bobo::os::notify_give(task);
}
bool downloading() { return running.load() && fullBook.load() && !stopping.load(); }
bool activeDownload() { return downloading() && failed.load() < 0; }
bool isChapterAvailable(const char* id, uint32_t chapter) { return WeReadStore::isChapterDownloaded(id, chapter); }
bool chapterFailed(const char* id, uint32_t chapter) {
  std::lock_guard<std::mutex> lock(control);
  return !strcmp(activeBook, id) && failed.load() == static_cast<int>(chapter);
}
bool chapterNeedsPurchase(const char* id, uint32_t chapter) { return chapterFailed(id, chapter) && failedPaid.load(); }
}  // namespace WeReadStreamer
