#include "AppImportSession.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <new>

#include <bobo/net.h>
#include "apps/AppRegistry.h"
#include "network/CrossPointWebServer.h"
#include <bobo/os.h>
#include <bobo/time.h>
namespace {
// ZipFile's central-directory reads keep 256-byte names on the stack; JSON
// documents and file buffers live in PSRAM.
constexpr uint32_t kWorkerStack = 12 * 1024;
constexpr uint32_t kExitWaitMs = 30000;
constexpr uint32_t kProgressRedrawMs = 1500;  // e-ink: a few progress steps, not a stream
constexpr int kServeRounds = 32;              // handleClient calls per loop pass
}  // namespace

AppImportSession::AppImportSession() = default;

AppImportSession::~AppImportSession() {
  for (uint32_t waited = 0; busy_ && waited < kExitWaitMs; waited += 50) bobo::os::sleep_ms(50);
  stopWeb();
}

void AppImportSession::end() {
  for (uint32_t waited = 0; busy_ && waited < kExitWaitMs; waited += 50) bobo::os::sleep_ms(50);
  if (busy_ && task_) {
    LOG_ERR("IMPORT", "worker still busy on exit, stopping it");
    bobo::os::task_delete(task_);
    task_ = nullptr;
    busy_ = false;
  }
  finished_ = false;
  job_ = Job::None;
  stopWeb();
  packages_.clear();
  packages_.shrink_to_fit();
  scannedPackages_.clear();
  scanned_ = false;
}

void AppImportSession::rescan() {
  if (busy_ || finished_) {
    rescanWanted_ = true;
    return;
  }
  start(Job::Scan, -1);
}

void AppImportSession::install(const int index) {
  if (busy_ || finished_ || index < 0 || index >= static_cast<int>(packages_.size()) || !packages_[index].ok())
    return;
  if (failedIndex_ == index) failedIndex_ = -1;
  start(Job::Install, index);
}

bool AppImportSession::remove(const int index) {
  if (busy_ || index < 0 || index >= static_cast<int>(packages_.size())) return false;
  const bool ok = apps::import::removePackage(packages_[index]);
  if (ok) {
    packages_.erase(packages_.begin() + index);
    failedIndex_ = -1;
  }
  return ok;
}

void AppImportSession::start(const Job job, const int index) {
  job_ = job;
  jobIndex_ = index;
  done_ = 0;
  total_ = job == Job::Install ? packages_[index].installBytes : 0;
  drawnDone_ = 0;
  lastProgressDraw_ = bobo::time::millis();
  busy_ = true;
  if (bobo::os::spawn({"app_import", kWorkerStack, 1, bobo::os::Core::Background}, worker, this, &task_)) return;
  LOG_ERR("IMPORT", "could not start the worker");
  busy_ = false;
  task_ = nullptr;
  if (job == Job::Install) {
    failedIndex_ = index;
    failure_ = tr(STR_IMPORT_FAILED);
  }
  job_ = Job::None;
  jobIndex_ = -1;
}

void AppImportSession::worker(void* arg) {
  auto* self = static_cast<AppImportSession*>(arg);
  bool ok = false;
  switch (self->job_) {
    case Job::Scan:
      self->scannedPackages_ = apps::import::scan();
      ok = true;
      break;
    case Job::Install:
      ok = apps::import::install(self->packages_[self->jobIndex_], self->error_,
                                 [self](const uint32_t done, const uint32_t total) {
                                   self->done_ = done;
                                   self->total_ = total;
                                 });
      break;
    case Job::None:
      break;
  }
  self->jobOk_ = ok;
  self->task_ = nullptr;
  self->finished_ = true;  // before busy_: start() refuses while either is set
  self->busy_ = false;
  bobo::os::task_exit();
}

bool AppImportSession::poll() {
  bool changed = false;
  if (server_ && server_->isRunning()) {
    for (int i = 0; i < kServeRounds && server_->isRunning(); ++i) server_->handleClient();
    if (server_->appImportChanges() != seenChanges_) {
      seenChanges_ = server_->appImportChanges();
      rescan();  // a package arrived or was deleted on the web page
    }
    if (!bobo::net::wifi::connected()) {
      stopWeb();
      web_ = Web::NoWifi;
      changed = true;
    }
  }
  if (!busy_ && finished_) {
    const Job job = job_;
    const int index = jobIndex_;
    job_ = Job::None;
    jobIndex_ = -1;
    finished_ = false;
    if (job == Job::Scan) {
      packages_ = std::move(scannedPackages_);
      scannedPackages_.clear();
      scanned_ = true;
      failedIndex_ = -1;
    } else if (job == Job::Install) {
      apps::registry().invalidate();
      apps::registry().list();  // rescan here, not on the render task
      if (jobOk_ && index >= 0 && index < static_cast<int>(packages_.size())) {
        installedId_ = packages_[index].id;
        if (failedIndex_ == index) failedIndex_ = -1;
      } else {
        failedIndex_ = index;
        failure_ = error_.empty() ? std::string(tr(STR_IMPORT_FAILED)) : error_;
      }
    }
    changed = true;
    if (rescanWanted_) {
      rescanWanted_ = false;
      start(Job::Scan, -1);
    }
  } else if (busy_ && job_ == Job::Install && bobo::time::millis() - lastProgressDraw_ > kProgressRedrawMs &&
             done_ != drawnDone_) {
    lastProgressDraw_ = bobo::time::millis();
    drawnDone_ = done_;
    changed = true;
  }
  return changed;
}

uint32_t AppImportSession::percent() const {
  const uint32_t total = std::max<uint32_t>(1, total_);
  return std::min<uint32_t>(100, static_cast<uint32_t>(done_ * 100ull / total));
}

const char* AppImportSession::failure(const int index) const {
  return failedIndex_ == index && index >= 0 ? failure_.c_str() : nullptr;
}

std::string AppImportSession::takeInstalled() {
  std::string id;
  id.swap(installedId_);
  return id;
}

void AppImportSession::startWeb() {
  if (server_ && server_->isRunning()) return;
  if (!bobo::net::online() || !bobo::net::wifi::connected()) {
    web_ = Web::NoWifi;
    return;
  }
  server_.reset(new (std::nothrow) CrossPointWebServer());
  if (server_) server_->begin(CrossPointWebServer::Mode::AppImport);
  if (!server_ || !server_->isRunning()) {
    server_.reset();
    web_ = Web::Failed;
    return;
  }
  seenChanges_ = server_->appImportChanges();
  url_ = std::string("http://") + bobo::net::wifi::localIP().toString().c_str() + "/apps";
  web_ = Web::On;
}

void AppImportSession::stopWeb() {
  if (server_) {
    server_->stop();
    server_.reset();
  }
  if (web_ == Web::On) web_ = Web::Off;
  url_.clear();
}
