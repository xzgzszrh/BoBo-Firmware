#include "WeReadJobRunner.h"
#include "apps/WeReadInstall.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <Memory.h>
#include <bobo/mem.h>

#include <cstring>
#include <optional>

#include <bobo/net.h>
#include <bobo/os.h>
#include <bobo/time.h>
namespace {
constexpr uint32_t kWorkerStack = 14 * 1024;
constexpr uint32_t kDiagnosticIntervalMs = 5000;
constexpr uint32_t kWifiWaitMs = 15000;
WeReadClient::Operation::Kind kindFor(const WeReadJobRunner::Job job) {
  switch (job) {
    case WeReadJobRunner::Job::Login:
    case WeReadJobRunner::Job::SyncShelf:
      return WeReadClient::Operation::Kind::Sync;
    case WeReadJobRunner::Job::BookDetail:
      return WeReadClient::Operation::Kind::Detail;
    case WeReadJobRunner::Job::DownloadBook:
      return WeReadClient::Operation::Kind::Download;
    case WeReadJobRunner::Job::None:
      break;
  }
  return WeReadClient::Operation::Kind::Sync;
}
}  // namespace

struct WeReadJobRunner::Worker {
  std::atomic<unsigned> owners{1};
  // Acquired before queue publication, including the already-connected path.
  std::optional<bobo::net::Lease> wifi_{std::in_place};
  WeReadClient::Operation operation_;
  // Owned input: the submitting Activity can disappear before dequeue. Keeping
  // the 952-byte record here avoids another allocation or a large task local.
  WeReadStore::ShelfRecord book_{};
  bool hasBook_ = false;
  WeReadClient::DownloadOptions options_{};
  WeReadClient::Operation::ShelfCoverScope coverScope_ = WeReadClient::Operation::ShelfCoverScope::None;
  std::mutex mutex_;
  std::atomic<bool> stopRequested_{false};
  std::atomic<bool> uiDirty_{false};
  std::atomic<Job> job_{Job::None};
  std::atomic<State> state_{State::Idle};
  std::atomic<WeReadClient::Error> error_{WeReadClient::Error::Ok};
  std::atomic<WeReadClient::Operation::ProgressStage> stage_{WeReadClient::Operation::ProgressStage::Chapters};
  std::atomic<uint32_t> completed_{0};
  std::atomic<uint32_t> total_{0};
  std::atomic<bool> authenticated_{false};
  char qrUrl_[256] = {};
  char finalPath_[160] = {};
  void run();
  WeReadClient::Operation::Event step();
  bool captureProgress();
};

struct WeReadJobRunner::Dispatcher {
  static_assert(sizeof(Worker) <= 10 * 1024, "WeRead request exceeds its fixed heap budget");
  std::mutex mutex;
  Worker* queue[kQueueCapacity]{};
  Worker* active = nullptr;
  unsigned queued = 0, reserved = 0;
  bobo::os::TaskHandle task = nullptr;
  unsigned stackHwm = 0;
  bool stackSampled = false, reported = false;
  uint32_t lastReport = 0;

  // Caller holds mutex; removing a queued request never starts its operation.
  Worker* remove(unsigned index) {
    auto* worker = queue[index];
    for (unsigned i = index + 1; i < queued; ++i) queue[i - 1] = queue[i];
    queue[--queued] = nullptr;
    return worker;
  }
  Diagnostics snapshot() const {
    return {task ? 1u : 0u, active ? 1u : 0u, queued, reserved, active && active->stopRequested_.load() ? 1u : 0u,
            stackHwm,       stackSampled};
  }
};

WeReadJobRunner::Dispatcher& WeReadJobRunner::dispatcher() {
  static_assert(sizeof(Dispatcher) <= 256, "WeRead dispatcher metadata exceeds its static budget");
  static Dispatcher instance;
  return instance;
}
WeReadJobRunner::Diagnostics WeReadJobRunner::diagnostics() {
  auto& d = dispatcher();
  std::lock_guard<std::mutex> lock(d.mutex);
  return d.snapshot();
}
void WeReadJobRunner::diagnose(const char* reason, const bool workerContext) {
  auto& d = dispatcher();
  const uint32_t now = bobo::time::millis();
  // Only the worker reads its own HWM, at job boundaries or every five seconds.
  const unsigned hwm = workerContext ? bobo::os::stack_low_water(nullptr) : 0;
  Diagnostics data;
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    if (workerContext) {
      d.stackHwm = hwm;
      d.stackSampled = true;
    }
    if (d.reported && static_cast<uint32_t>(now - d.lastReport) < kDiagnosticIntervalMs) return;
    d.reported = true;
    d.lastReport = now;
    data = d.snapshot();
  }
  constexpr uint32_t caps = bobo::mem::Internal | bobo::mem::Byte;
  LOG_INF("WRJOB",
          "%s workers=%u active=%u queued=%u reserved=%u cancelled_running=%u int8_free=%u largest=%u "
          "worker_hwm=%u sampled=%u",
          reason, data.workers, data.active, data.queued, data.reserved, data.cancelledRunning,
          static_cast<unsigned>(bobo::mem::free_size(caps)),
          static_cast<unsigned>(bobo::mem::largest_free_block(caps)), data.stackHwm,
          static_cast<unsigned>(data.stackSampled));
}

WeReadJobRunner::WeReadJobRunner(GfxRenderer&) {}
WeReadJobRunner::~WeReadJobRunner() { reset(); }
void WeReadJobRunner::release(Worker* worker) {
  if (worker && worker->owners.fetch_sub(1) == 1) delete worker;
}
void WeReadJobRunner::taskTrampoline(void*) {
  auto& d = dispatcher();
  for (;;) {
    bobo::os::notify_take(true, bobo::os::kForever);
    for (;;) {
      Worker* worker;
      {
        std::lock_guard<std::mutex> lock(d.mutex);
        if (!d.queued) break;
        worker = d.remove(0);
        d.active = worker;
      }
      diagnose("run", true);
      worker->run();
      // Release TLS/storage and the lease even when the UI retains the result.
      worker->operation_.reset();
      worker->wifi_.reset();
      {
        std::lock_guard<std::mutex> lock(d.mutex);
        d.active = nullptr;
      }
      release(worker);
      diagnose("done", true);
    }
  }
}

void WeReadJobRunner::Worker::run() {
  if (!weread::installed() || stopRequested_.load()) {
    state_.store(State::Cancelled);
    uiDirty_.store(true);
    return;
  }
  // The radio for the job: usually up already (the page connected), else brought up here.
  wifi_->wait(kWifiWaitMs, &stopRequested_);
  bobo::net::Transfer transfer;
  // Begin only after dequeue, so queued logins do not age their QR timeout or
  // snapshot the session before an earlier login finishes. Never replay begin.
  if (!(job_.load() == Job::Login
            ? operation_.beginLogin()
            : operation_.begin(kindFor(job_.load()), hasBook_ ? &book_ : nullptr, options_, coverScope_))) {
    error_.store(operation_.error());
    state_.store(State::Failed);
    uiDirty_.store(true);
    LOG_ERR("WRJOB", "Cannot begin operation: err=%u", static_cast<unsigned>(error_.load()));
    return;
  }
  uint32_t lastDiagnostic = bobo::time::millis();
  while (!stopRequested_.load()) {
    const auto s = state_.load();
    if (s != State::Running && s != State::AwaitingScan) {
      break;
    }

    const auto event = step();
    // A step that already completed publishes its result; cancel only unfinished work.
    if (stopRequested_.load() && event != WeReadClient::Operation::Event::Complete) break;
    bool changed = captureProgress();
    const uint32_t now = bobo::time::millis();
    if (static_cast<uint32_t>(now - lastDiagnostic) >= kDiagnosticIntervalMs) {
      diagnose("progress", true);
      lastDiagnostic = now;
    }

    switch (event) {
      case WeReadClient::Operation::Event::None:
        if (changed) uiDirty_.store(true);
        break;
      case WeReadClient::Operation::Event::QrReady: {
        std::lock_guard<std::mutex> lock(mutex_);
        strncpy(qrUrl_, operation_.qrUrl(), sizeof(qrUrl_) - 1);
        qrUrl_[sizeof(qrUrl_) - 1] = '\0';
        state_.store(State::AwaitingScan);
        uiDirty_.store(true);
        LOG_INF("WRJOB", "awaiting QR scan");
        break;
      }
      case WeReadClient::Operation::Event::Authenticated: {
        std::lock_guard<std::mutex> lock(mutex_);
        authenticated_.store(true);
        state_.store(State::Running);
        qrUrl_[0] = '\0';
        uiDirty_.store(true);
        LOG_INF("WRJOB", "authenticated");
        break;
      }
      case WeReadClient::Operation::Event::DetailReady:
      case WeReadClient::Operation::Event::ChapterRangeReady:
      case WeReadClient::Operation::Event::ChapterComplete:
        uiDirty_.store(true);
        break;
      case WeReadClient::Operation::Event::Complete: {
        std::lock_guard<std::mutex> lock(mutex_);
        strncpy(finalPath_, operation_.finalPath(), sizeof(finalPath_) - 1);
        finalPath_[sizeof(finalPath_) - 1] = '\0';
        state_.store(State::Succeeded);
        uiDirty_.store(true);
        LOG_INF("WRJOB", "job complete");
        break;
      }
      case WeReadClient::Operation::Event::Cancelled:
        state_.store(State::Cancelled);
        uiDirty_.store(true);
        LOG_INF("WRJOB", "job cancelled");
        break;
      case WeReadClient::Operation::Event::Failed:
        error_.store(operation_.error());
        state_.store(State::Failed);
        uiDirty_.store(true);
        LOG_ERR("WRJOB", "job failed: err=%u", static_cast<unsigned>(error_.load()));
        break;
    }

    const auto endState = state_.load();
    if (endState == State::Succeeded || endState == State::Failed || endState == State::Cancelled) {
      break;
    }

    bobo::os::sleep_ms(10);
  }

  const auto endState = state_.load();
  if (stopRequested_.load() && (endState == State::Running || endState == State::AwaitingScan)) {
    operation_.cancel();
    operation_.step();
    state_.store(State::Cancelled);
    uiDirty_.store(true);
  }
}

bool WeReadJobRunner::failStart(const WeReadClient::Error error, const char* reason) {
  // Some callers ignore start's return value and only consume poll(). This
  // allocation-free failure state prevents an indefinitely busy page on OOM/full.
  startError_.store(error);
  startDirty_.store(true);
  LOG_ERR("WRJOB", "%s", reason);
  diagnose("rejected");
  return false;
}
bool WeReadJobRunner::start(Job job, const WeReadStore::ShelfRecord* book, WeReadClient::DownloadOptions options,
                            WeReadClient::Operation::ShelfCoverScope coverScope) {
  reset();
  if (!weread::installed() || job == Job::None) return false;
  auto& d = dispatcher();
  bool full;
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    full = d.queued + d.reserved >= kQueueCapacity;
    if (!full) ++d.reserved;
  }
  if (full) return failStart(WeReadClient::Error::Unavailable, "Request queue full");

  // The intrusive request can outlive its Activity. Reservations bound even
  // concurrent allocations; the large operation stays off the internal stack.
  auto worker = makeUniqueNoThrow<Worker>();
  if (!worker) {
    {
      std::lock_guard<std::mutex> lock(d.mutex);
      --d.reserved;
    }
    return failStart(WeReadClient::Error::OutOfMemory, "OOM: worker state");
  }
  if (book) worker->book_ = *book;
  worker->hasBook_ = book != nullptr;
  worker->options_ = options;
  worker->coverScope_ = coverScope;
  worker->job_.store(job);
  worker->state_.store(State::Running);
  worker->uiDirty_.store(true);
  // A new worker needs one 14 KB block of internal RAM for its stack. A background job that
  // just stopped for the 微信读书 app (a 画报 pull) frees it within moments: wait for that,
  // up to 1.5 s, instead of failing the tap.
  const auto roomForWorker = [&d] {
    {
      std::lock_guard<std::mutex> lock(d.mutex);
      if (d.task) return true;  // the running worker takes the job
    }
    return bobo::mem::largest_free_block(bobo::mem::Internal | bobo::mem::Byte) >= kWorkerStack + 1024;
  };
  for (uint32_t waited = 0; waited < 1500 && !roomForWorker(); waited += 50) bobo::time::delay(50);
  bool created = true;
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    --d.reserved;
    if (!d.task) {
      created = bobo::os::spawn({"WeReadJob", kWorkerStack, 1, bobo::os::Core::Background}, taskTrampoline, nullptr, &d.task);
      if (!created) d.task = nullptr;
    }
    if (created) {
      worker->owners.store(2);
      worker_ = worker.release();
      d.queue[d.queued++] = worker_;
      bobo::os::notify_give(d.task);
    }
  }
  if (!created) {
    worker.reset();  // Return the pre-publication lease before reporting failure.
    return failStart(WeReadClient::Error::OutOfMemory, "Cannot create worker task");
  }
  diagnose("accepted");
  return true;
}
void WeReadJobRunner::cancel() {
  if (!worker_) return;
  auto& d = dispatcher();
  Worker* removed = nullptr;
  {
    std::lock_guard<std::mutex> lock(d.mutex);
    const auto state = worker_->state_.load();
    if (state == State::Running || state == State::AwaitingScan) worker_->stopRequested_.store(true);
    for (unsigned i = 0; i < d.queued; ++i) {
      if (d.queue[i] != worker_) continue;
      removed = d.remove(i);
      removed->state_.store(State::Cancelled);
      removed->uiDirty_.store(true);
      break;
    }
  }
  if (removed) {
    // Never begun: no HTTP/cleanup step is needed, and capacity is reusable now.
    removed->wifi_.reset();
    release(removed);
  }
  diagnose("cancel");
}
void WeReadJobRunner::reset() {
  cancel();
  release(worker_);
  worker_ = nullptr;
  startError_.store(WeReadClient::Error::Ok);
  startDirty_.store(false);
}
bool WeReadJobRunner::poll() {
  if (worker_) diagnose("poll");
  return worker_ ? worker_->uiDirty_.exchange(false) : startDirty_.exchange(false);
}
WeReadJobRunner::State WeReadJobRunner::state() const {
  return worker_ ? worker_->state_.load() : startError_.load() == WeReadClient::Error::Ok ? State::Idle : State::Failed;
}
WeReadJobRunner::Job WeReadJobRunner::job() const { return worker_ ? worker_->job_.load() : Job::None; }
bool WeReadJobRunner::busy() const { return state() == State::Running || state() == State::AwaitingScan; }
WeReadClient::Error WeReadJobRunner::error() const { return worker_ ? worker_->error_.load() : startError_.load(); }
bool WeReadJobRunner::copyQrUrl(char* destination, size_t size) const {
  if (!worker_ || !destination || !size) return false;
  std::lock_guard<std::mutex> lock(worker_->mutex_);
  if (worker_->state_.load() != State::AwaitingScan) return false;
  const size_t length = strlen(worker_->qrUrl_);
  if (length >= size) return false;
  memcpy(destination, worker_->qrUrl_, length + 1);
  return true;
}
const char* WeReadJobRunner::finalPath() const { return worker_ ? worker_->finalPath_ : ""; }
WeReadClient::Operation::ProgressStage WeReadJobRunner::stage() const {
  return worker_ ? worker_->stage_.load() : WeReadClient::Operation::ProgressStage::Chapters;
}
uint32_t WeReadJobRunner::completed() const { return worker_ ? worker_->completed_.load() : 0; }
uint32_t WeReadJobRunner::total() const { return worker_ ? worker_->total_.load() : 0; }
bool WeReadJobRunner::authenticated() const { return worker_ && worker_->authenticated_.load(); }

WeReadClient::Operation::Event WeReadJobRunner::Worker::step() { return operation_.step(); }

bool WeReadJobRunner::Worker::captureProgress() {
  const auto stage = operation_.progressStage();
  const uint32_t completed = operation_.progressCompleted();
  const uint32_t total = operation_.progressTotal();
  const bool worthRepainting = stage != stage_.load() || total != total_.load() ||
                               WeReadClient::Operation::progressDecile(completed_.load(), total_.load()) !=
                                   WeReadClient::Operation::progressDecile(completed, total);
  stage_.store(stage);
  completed_.store(completed);
  total_.store(total);
  return worthRepainting;
}

WeReadJobRunner::Job WeReadJobRunner::activeJob() {
  auto& d = dispatcher();
  std::lock_guard<std::mutex> lock(d.mutex);
  return d.active ? d.active->job_.load() : d.queued ? d.queue[0]->job_.load() : Job::None;
}
