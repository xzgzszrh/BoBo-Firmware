#include "AppStoreSession.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "apps/AppRegistry.h"
#include "apps/WeReadInstall.h"
#include "network/CloudLinks.h"
#include "components/UiDensity.h"
#include <bobo/os.h>
#include <bobo/time.h>
namespace {
constexpr uint32_t kWifiWaitMs = 15000;
constexpr uint32_t kProgressRedrawMs = 1500;  // e-ink: a few progress steps, not a stream
constexpr uint32_t kIconRedrawMs = 3000;      // icons arriving one by one share a refresh
constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS handshake, like WeReadBackground's worker
// Store icons come at the launcher size: 40 px on the S3, 56 px on the Plus.
constexpr int kIconMaxPx = ui::pick(40, 56);
// One store request at a time, also across sessions: a request a closed store left running ends
// before the next store's first one starts (two TLS sessions exhaust internal RAM; two installs of
// one app would share its staging folder). Only workers take it, never the UI task.
std::mutex workerMutex;
}  // namespace

std::mutex& AppStoreSession::workerLock() { return workerMutex; }

// One request, shared by the session and its worker task (like CloudAppJob): leaving the
// store only marks it cancelled and lets go of it. The worker finishes the step it is in,
// lets go of its connection, TLS context and Wi-Fi lease itself, and ends; nothing waits for
// it and nothing kills it.
struct AppStoreSession::Work {
  Job job = Job::None;
  uint32_t readerGeneration = apps::readerInstallGeneration();
  apps::StoreApp app;          // a copy: the session's catalog may be gone when the worker runs
  apps::StoreListing fetched;  // the catalog's result
  std::string error;
  bool ok = false;  // written before done
  std::atomic<bool> cancelled{false};
  std::atomic<bool> done{false};
  std::atomic<uint32_t> bytes{0};
  std::atomic<uint32_t> total{0};
};

AppStoreSession::~AppStoreSession() {
  if (work_) work_->cancelled.store(true);  // end() has run on every normal exit
}

void AppStoreSession::begin() {
  if (cloudlinks::enabled) wifi_.connect();
  reload();
}

void AppStoreSession::end(GfxRenderer&) {
  // Never waits (a cold join's dead TCP period once froze this for 15 s, and the old forced
  // stop leaked the request's lease, socket and TLS context).
  if (work_) {
    work_->cancelled.store(true);
    if (!work_->done.load()) LOG_INF("STORE", "left during a request: its worker ends on its own");
    work_.reset();
  }
  busy_ = false;
  job_ = Job::None;
  jobIndex_ = -1;
  wifi_.release();
  icons_.clear();
  icons_.shrink_to_fit();
  catalog_.clear();
  catalog_.shrink_to_fit();
  mineStart_ = 0;
  mineSkipped_ = 0;
  mineListed_ = false;
  reloadPending_ = false;
}

void AppStoreSession::reload() {
  if (busy_ || work_) {
    reloadPending_ = true;  // startNext() runs it after the request
    return;
  }
  reloadPending_ = false;
  status_ = tr(STR_STORE3_LOADING);
  start(Job::Catalog, -1);
}

void AppStoreSession::start(const Job job, const int index) {
  if (busy_ || work_) return;
  std::shared_ptr<Work> work = std::make_shared<Work>();
  work->job = job;
  if (index >= 0 && index < static_cast<int>(catalog_.size())) {
    work->app = catalog_[index];
    // The account's own upload of the version the store publishes is that store app: installed
    // as such, it carries no 我的应用 marker and later store updates simply replace it.
    if (work->app.mine) {
      const int published = find(work->app.id.c_str());
      if (published >= 0 && catalog_[published].version == work->app.version) work->app = catalog_[published];
    }
  }
  if (job == Job::Install) work->total = work->app.size;
  job_ = job;
  jobIndex_ = index;
  drawnDone_ = 0;
  lastProgressDraw_ = bobo::time::millis();
  busy_ = true;
  work_ = work;
  auto* holder = new (std::nothrow) std::shared_ptr<Work>(std::move(work));
  if (holder && bobo::os::spawn({"app_store", kWorkerStack, 1, bobo::os::Core::Background}, worker, holder)) return;
  delete holder;
  LOG_ERR("STORE", "could not start the worker");
  busy_ = false;
  work_.reset();
  job_ = Job::None;
  jobIndex_ = -1;
  if (job == Job::Catalog) {
    status_ = tr(STR_STORE_NETWORK_ERROR);
  } else if (job == Job::Install) {
    failedIndex_ = index;
    failure_ = tr(STR_STORE_INSTALL_FAILED);
  } else if (index >= 0 && index < static_cast<int>(icons_.size())) {
    icons_[index].state = IconSlot::State::Failed;
  }
}

void AppStoreSession::worker(void* arg) {
  auto* holder = static_cast<std::shared_ptr<Work>*>(arg);
  std::shared_ptr<Work> work = std::move(*holder);
  delete holder;
  {
    std::lock_guard<std::mutex> one(workerMutex);
    // Its own lease, held across the request and the retries inside mcp::http*: leaving the
    // store does not take the radio from under it, and it lets go here, not at a kill.
    // Taken by wait(): a request cancelled while it queued never touches the radio.
    bobo::net::Lease wifi(false, /*user=*/true);
    bool ok = false;
    if (work->cancelled.load()) {
      // the store was left before this request started
    } else if (cloudlinks::enabled && !(work->job == Job::Install && work->app.bundled) &&
               !wifi.wait(kWifiWaitMs, &work->cancelled)) {
      // With no cloud the catalog is local; a bundled package always installs from flash.
      work->error = tr(STR_STORE_NO_WIFI);
    } else if (!work->cancelled.load()) {
      switch (work->job) {
        case Job::Catalog:
          ok = apps::fetchCatalog(work->fetched, work->error);
          break;
        case Job::Install: {
          Work* w = work.get();
          ok = apps::install(
              work->app,
              [w](uint32_t done, uint32_t total) {
                w->bytes = done;
                w->total = total;
              },
              work->error, w->readerGeneration);
          break;
        }
        case Job::Icon:
          ok = apps::fetchIcon(work->app);
          break;
        case Job::None:
          break;
      }
    }
    work->ok = ok;
  }
  work->done.store(true);
  work.reset();
  bobo::os::task_exit();
}

bool AppStoreSession::poll() {
  bool changed = false;
  if (work_ && work_->done.load()) {
    const std::shared_ptr<Work> work = std::move(work_);
    work_.reset();
    busy_ = false;
    const Job job = job_;
    const int index = jobIndex_;
    job_ = Job::None;
    jobIndex_ = -1;
    switch (job) {
      case Job::Catalog:
        if (work->ok) {
          catalog_ = std::move(work->fetched.apps);
          mineStart_ = static_cast<int>(catalog_.size());
          catalog_.reserve(catalog_.size() + work->fetched.mine.size());
          for (auto& app : work->fetched.mine) catalog_.push_back(std::move(app));
          mineSkipped_ = work->fetched.mineSkipped;
          mineListed_ = work->fetched.mineListed;
          loaded_ = true;
          status_.clear();
          icons_.clear();
          icons_.resize(catalog_.size());
          failedIndex_ = pendingInstall_ = -1;
        } else {
          status_ = work->error;
        }
        changed = true;
        break;
      case Job::Install:
        apps::registry().invalidate();
        apps::registry().list();  // rescan here, not on the render task
        if (work->ok) {
          if (failedIndex_ == index) failedIndex_ = -1;
        } else {
          failedIndex_ = index;
          failure_ = work->error.empty() ? std::string(tr(STR_STORE_INSTALL_FAILED)) : work->error;
        }
        // The installed icon.bin replaces the cached one on the next showIcons().
        if (index >= 0 && index < static_cast<int>(icons_.size())) icons_[index] = IconSlot{};
        changed = true;
        break;
      case Job::Icon:
        if (index >= 0 && index < static_cast<int>(icons_.size()) && (!work->ok || !loadIcon(index)))
          icons_[index].state = IconSlot::State::Failed;
        break;
      case Job::None:
        break;
    }
    if (job == Job::Icon) {
      // Redraw once the icons on screen are all in, or every few seconds.
      const bool more = std::any_of(icons_.begin(), icons_.end(),
                                    [](const IconSlot& s) { return s.state == IconSlot::State::Wanted; });
      if (!more || bobo::time::millis() - lastProgressDraw_ > kIconRedrawMs) {
        lastProgressDraw_ = bobo::time::millis();
        changed = true;
      }
    }
  } else if (busy_ && work_ && job_ == Job::Install && bobo::time::millis() - lastProgressDraw_ > kProgressRedrawMs &&
             work_->bytes.load() != drawnDone_) {
    lastProgressDraw_ = bobo::time::millis();
    drawnDone_ = work_->bytes.load();
    changed = true;
  }
  startNext();
  return changed;
}

void AppStoreSession::startNext() {
  if (busy_ || work_) return;
  if (loaded_ && pendingInstall_ >= 0) {
    const int index = pendingInstall_;
    pendingInstall_ = -1;
    start(Job::Install, index);
    return;
  }
  if (reloadPending_) {
    reloadPending_ = false;
    status_ = tr(STR_STORE3_LOADING);
    start(Job::Catalog, -1);
    return;
  }
  if (!loaded_) return;
  for (size_t i = 0; i < icons_.size(); ++i) {
    if (icons_[i].state != IconSlot::State::Wanted) continue;
    start(Job::Icon, static_cast<int>(i));
    return;
  }
}

int AppStoreSession::find(const char* id) const {
  for (int i = 0; id && i < mineStart_; ++i)
    if (catalog_[i].id == id) return i;
  return -1;
}

int AppStoreSession::findMine(const char* id) const {
  for (int i = mineStart_; id && i < static_cast<int>(catalog_.size()); ++i)
    if (catalog_[i].id == id) return i;
  return -1;
}

AppStoreSession::Action AppStoreSession::action(const int index) const {
  if (busy_ && job_ == Job::Install && jobIndex_ == index) return Action::Downloading;
  if (pendingInstall_ == index) return Action::Waiting;
  const auto& app = catalog_[index];
  const apps::AppInfo* installed = apps::registry().find(std::string(app.id.c_str()));
  if (!installed) return Action::Get;
  return apps::compareVersions(app.version.c_str(), installed->version.c_str()) > 0 ? Action::Update : Action::Open;
}

std::string AppStoreSession::actionLabel(const int index) const {
  switch (action(index)) {
    case Action::Get:
      return catalog_[index].mine ? tr(STR_IMPORT_INSTALL) : tr(STR_STORE_GET);
    case Action::Open:
      return tr(STR_STORE3_OPEN);
    case Action::Update:
      return tr(STR_STORE_UPDATE);
    case Action::Waiting:
      return tr(STR_STORE3_WAITING);
    case Action::Downloading: {
      const uint32_t done = work_ ? work_->bytes.load() : 0;
      const uint32_t total = std::max<uint32_t>(1, work_ ? work_->total.load() : 0);
      char text[48];
      snprintf(text, sizeof(text), tr(STR_STORE3_DOWNLOADING_FMT),
               static_cast<unsigned>(std::min<uint32_t>(100, done * 100ull / total)));
      return text;
    }
  }
  return std::string();
}

void AppStoreSession::install(const int index) {
  if (!loaded_ || index < 0 || index >= static_cast<int>(catalog_.size())) return;
  if ((busy_ && job_ == Job::Install && jobIndex_ == index) || pendingInstall_ == index) return;
  if (failedIndex_ == index) failedIndex_ = -1;
  // A 微信读书 uninstall that could not finish (its background work was busy) refuses every
  // install until it does: finish it now (it is idempotent), else say why instead of 安装失败.
  if (catalog_[index].id == weread::kPackageId && weread::removalPending() &&
      !apps::registry().uninstall(weread::kPackageId)) {
    failedIndex_ = index;
    failure_ = tr(STR_APP_UNINSTALL_INCOMPLETE);
    return;
  }
  if (busy_ || work_) {
    pendingInstall_ = index;  // right after the running request
    return;
  }
  start(Job::Install, index);
}

const char* AppStoreSession::failure(const int index) const {
  return failedIndex_ == index && index >= 0 ? failure_.c_str() : nullptr;
}

bool AppStoreSession::hasUpdate(const int index) const {
  const auto& app = catalog_[index];
  const apps::AppInfo* installed = apps::registry().find(std::string(app.id.c_str()));
  return installed && apps::compareVersions(app.version.c_str(), installed->version.c_str()) > 0;
}

int AppStoreSession::updateCount() const {
  int count = 0;
  for (int i = 0; i < mineStart_; ++i) count += hasUpdate(i) ? 1 : 0;
  return count;
}

const appicon::Bitmap* AppStoreSession::icon(const int index) const {
  if (index < 0 || index >= static_cast<int>(icons_.size())) return nullptr;
  return icons_[index].bitmap.bits.empty() ? nullptr : &icons_[index].bitmap;
}

bool AppStoreSession::loadIcon(const int index) {
  IconSlot& slot = icons_[index];
  const auto& app = catalog_[index];
  const std::string id(app.id.c_str());
  const apps::AppInfo* installed = apps::registry().find(id);
  bool ok = installed && installed->hasIcon && appicon::loadIcon(id, kIconMaxPx, slot.bitmap);
  if (!ok) {
    const std::string cached = apps::iconCachePath(app);
    ok = bobo::storage::exists(cached.c_str()) && appicon::loadIconFile(cached, kIconMaxPx, slot.bitmap);
  }
  if (ok) slot.state = IconSlot::State::OnCard;
  return ok;
}

void AppStoreSession::showIcons(const int* indices, const int count) {
  for (size_t i = 0; i < icons_.size(); ++i) {
    IconSlot& slot = icons_[i];
    const bool visible = std::find(indices, indices + count, static_cast<int>(i)) != indices + count;
    if (!visible) {
      // Only the rows on screen keep their bitmap in RAM.
      if (!slot.bitmap.bits.empty()) slot.bitmap = appicon::Bitmap{};
      if (slot.state == IconSlot::State::Wanted) slot.state = IconSlot::State::Unknown;
      continue;
    }
    if (!slot.bitmap.bits.empty()) continue;
    if (slot.state != IconSlot::State::Unknown && slot.state != IconSlot::State::OnCard) continue;
    if (!loadIcon(static_cast<int>(i)))
      slot.state = catalog_[i].file("icon.bin") ? IconSlot::State::Wanted : IconSlot::State::Missing;
  }
  startNext();
}
