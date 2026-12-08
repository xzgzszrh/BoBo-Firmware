#pragma once

#include <WeReadClient.h>
#include <WeReadStore.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>
#include <mutex>

class GfxRenderer;

// Each runner owns one request/result. All runners share one background task
// and a bounded FIFO; cancellation never force-deletes an in-flight HTTP task.
class WeReadJobRunner {
 public:
  enum class Job : uint8_t {
    None,
    // Full shelf refresh, optionally followed by a cover-thumbnail pass.
    SyncShelf,
    Login,
    // Book metadata + cover for one shelf entry.
    BookDetail,
    // Chapter download for one book, per DownloadOptions.
    DownloadBook,
  };

  enum class State : uint8_t {
    Idle,
    Running,
    // The server handed back a QR URL and is waiting for the phone to confirm.
    // copyQrUrl() succeeds in this state and the runner keeps polling on its own.
    AwaitingScan,
    Succeeded,
    Failed,
    Cancelled,
  };

  // Two waiting requests in addition to the one executing request.
  static constexpr unsigned kQueueCapacity = 2;
  struct Diagnostics {
    unsigned workers, active, queued, reserved, cancelledRunning;
    // Bytes, last sampled by the worker itself; valid only when stackSampled.
    unsigned stackHwm;
    bool stackSampled;
  };
  static Diagnostics diagnostics();

  explicit WeReadJobRunner(GfxRenderer& renderer);
  ~WeReadJobRunner();

  // Accepts `job` once into the FIFO. Running also covers queue wait. False
  // publishes Failed through poll() (except Job::None, which only resets).
  // Operation validation happens on the worker and can also publish Failed.
  bool start(Job job, const WeReadStore::ShelfRecord* book = nullptr, WeReadClient::DownloadOptions options = {},
             WeReadClient::Operation::ShelfCoverScope coverScope = WeReadClient::Operation::ShelfCoverScope::None);
  // Cancels this request cooperatively; the shared worker remains available.
  // A result completed by the in-flight step still publishes Succeeded.
  void cancel();
  // Cancels this request and releases the UI owner; an active HTTP may outlive it.
  void reset();

  // Non-blocking query called by UI loop: returns true when state or progress changed.
  bool poll();

  State state() const;
  Job job() const;
  static Job activeJob();
  bool busy() const;
  WeReadClient::Error error() const;
  bool copyQrUrl(char* destination, size_t size) const;
  const char* finalPath() const;
  WeReadClient::Operation::ProgressStage stage() const;
  uint32_t completed() const;
  uint32_t total() const;
  bool authenticated() const;

 private:
  struct Worker;
  struct Dispatcher;
  Worker* worker_ = nullptr;
  std::atomic<WeReadClient::Error> startError_{WeReadClient::Error::Ok};
  std::atomic<bool> startDirty_{false};
  bool failStart(WeReadClient::Error error, const char* reason);
  static Dispatcher& dispatcher();
  static void diagnose(const char* reason, bool workerContext = false);
  static void taskTrampoline(void* param);
  static void release(Worker* worker);
};
