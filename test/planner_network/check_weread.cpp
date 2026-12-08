#include <GfxRenderer.h>
#include <NetworkStartup.h>
#include <activities/weread/WeReadJobRunner.h>
#include <network/BoBoCloud.h>
#include <planner/Planner.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>

using Runner = WeReadJobRunner;
inline std::atomic<bool> failWorkerAllocation{false};
void* operator new(size_t size, const std::nothrow_t&) noexcept {
  if (failWorkerAllocation.exchange(false)) return nullptr;
  return ::operator new(size);
}
void operator delete(void* ptr, const std::nothrow_t&) noexcept { ::operator delete(ptr); }

std::atomic<bool> holdPlanner{true};
std::atomic<unsigned> plannerCalls{0};
int bobocloud::plannerRequest(const char*, const std::string&, const std::string&, JsonDocument&,
                              const std::atomic<bool>*) {
  ++plannerCalls;
  waitFor([] { return !holdPlanner.load(); });
  return 200;
}
bool plannerIdle() {
  std::lock_guard<std::mutex> lock(taskMutex);
  return workerWaiting && !notifications;
}
planner::JobPtr beginPlanner() {
  holdPlanner = true;
  const auto before = plannerCalls.load();
  auto job = planner::start("GET", "today");
  assert(job);
  allowWorker(true);
  waitFor([&] { return plannerCalls > before; });
  assert(WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED);
  return job;
}
void finishPlanner(const planner::JobPtr& job) {
  holdPlanner = false;
  waitFor([&] { return job->done.load() && plannerIdle(); });
}
bool wereadIdle() {
  const auto data = Runner::diagnostics();
  if (data.active || data.queued || data.reserved) return false;
  std::lock_guard<std::mutex> lock(taskMutex);
  return wereadWaiting && !wereadNotifications;
}
void assertFailure(Runner& runner, WeReadClient::Error error) {
  assert(runner.state() == Runner::State::Failed && runner.error() == error);
  assert(!runner.busy() && runner.poll() && !runner.poll());
}
void finishSuccess(Runner& runner) {
  wereadTest::finishStep = true;
  waitFor(wereadIdle);
  assert(runner.state() == Runner::State::Succeeded);
  assert(!std::strcmp(runner.finalPath(), "/completed"));
  // Retaining a result must not retain the network lease or TLS operation.
  assert(WiFi.getMode() == WIFI_OFF && wereadTest::active == 0);
  runner.reset();
}
void assertOnce() {
  std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
  auto effects = wereadTest::effects;
  std::sort(effects.begin(), effects.end());
  assert(std::adjacent_find(effects.begin(), effects.end()) == effects.end());
}
size_t diagnosticLines() {
  std::lock_guard<std::mutex> lock(logMutex);
  return std::count_if(logs.begin(), logs.end(), [](const auto& line) { return line.find("int8_free=") != line.npos; });
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  GfxRenderer renderer;
  Runner runner(renderer);
  WiFi.autoConnect = true;
  auto plannerJob = beginPlanner();

  if (test == "create-failure" || test == "allocation-failure") {
    failWeReadCreation = test == "create-failure";
    failWorkerAllocation = test == "allocation-failure";
    assert(!runner.start(Runner::Job::SyncShelf));
    assertFailure(runner, WeReadClient::Error::OutOfMemory);
    const auto data = Runner::diagnostics();
    assert(!data.workers && !data.active && !data.queued && !data.reserved);
    assert(wereadCreations == 0 && taskDeletes == 0 && wereadTest::live == 0);
    finishPlanner(plannerJob);
    assert(WiFi.getMode() == WIFI_OFF);
    failWeReadCreation = false;
    plannerJob = beginPlanner();
  }

  if (test == "concurrent-admission") {
    constexpr unsigned count = 8;
    std::unique_ptr<Runner> runners[count];
    bool accepted[count]{};
    std::thread submitters[count];
    for (unsigned i = 0; i < count; ++i) {
      runners[i] = std::make_unique<Runner>(renderer);
      submitters[i] = std::thread([&, i] { accepted[i] = runners[i]->start(Runner::Job::SyncShelf); });
    }
    for (auto& thread : submitters) thread.join();
    assert(std::count(std::begin(accepted), std::end(accepted), true) == Runner::kQueueCapacity);
    const auto data = Runner::diagnostics();
    assert(data.workers == 1 && data.queued == Runner::kQueueCapacity && !data.reserved && !data.active);
    assert(wereadTest::begins == 0 && wereadTest::peakLive <= Runner::kQueueCapacity);
    for (unsigned i = 0; i < count; ++i)
      if (!accepted[i]) assertFailure(*runners[i], WeReadClient::Error::Unavailable);
    finishPlanner(plannerJob);
    assert(WiFi.getMode() == WIFI_STA);
    wereadTest::finishStep = true;
    allowWeReadWorker();
    waitFor(wereadIdle);
    assert(wereadTest::begins == Runner::kQueueCapacity && wereadTest::steps == Runner::kQueueCapacity);
    for (unsigned i = 0; i < count; ++i) {
      if (accepted[i]) assert(runners[i]->state() == Runner::State::Succeeded);
      runners[i].reset();
    }
  } else {
    wereadTest::failBegin = test == "begin-failure";
    assert(runner.start(Runner::Job::SyncShelf));
    assert(wereadCreations == 1 && wereadTest::begins == 0 && wereadTest::steps == 0);
    assert(runner.busy() && runner.poll());  // Queue wait remains compatible with existing pages.
    finishPlanner(plannerJob);
    assert(WiFi.getMode() == WIFI_STA && WiFi.status() == WL_CONNECTED);

    if (test == "cancel-before-run") {
      runner.cancel();
      assert(runner.poll() && runner.state() == Runner::State::Cancelled);
      assert(!Runner::diagnostics().queued && WiFi.getMode() == WIFI_OFF);
      runner.reset();
      assert(wereadTest::destructions == 1 && wereadTest::begins == 0 && wereadTest::cleanupSteps == 0);
      allowWeReadWorker();
      waitFor(wereadIdle);
      // The persistent task remains usable after all queued work was cancelled.
      plannerJob = beginPlanner();
      assert(runner.start(Runner::Job::Login));
      finishPlanner(plannerJob);
      waitFor([] { return wereadTest::steps == 1; });
      finishSuccess(runner);
    } else if (test == "begin-failure") {
      allowWeReadWorker();
      waitFor(wereadIdle);
      assertFailure(runner, WeReadClient::Error::Protocol);
      assert(wereadTest::begins == 1 && wereadTest::steps == 0 && WiFi.getMode() == WIFI_OFF);
      runner.reset();
      wereadTest::failBegin = false;
      plannerJob = beginPlanner();
      assert(runner.start(Runner::Job::SyncShelf));
      finishPlanner(plannerJob);
      waitFor([] { return wereadTest::steps == 1; });
      finishSuccess(runner);
    } else {
      allowWeReadWorker();
      waitFor([] { return wereadTest::steps == 1; });
      assert(Runner::diagnostics().active == 1 && wereadTest::peakActive == 1);

      if (test == "cancel" || test == "restart-stress" || test == "diagnostics") {
        if (test == "diagnostics") {
          const auto data = Runner::diagnostics();
          assert(data.stackSampled && data.stackHwm == 8192 && wereadHwmReads == 1);
          ticks.fetch_add(5000);
          runner.cancel();
          assert(logged("cancelled_running=1") && logged("int8_free=110000 largest=90000"));
          assert(logged("worker_hwm=8192 sampled=1"));
          const auto count = diagnosticLines();
          for (unsigned i = 0; i < 1000; ++i) runner.poll();
          assert(diagnosticLines() == count && wereadHwmReads == 1);
        }
        runner.reset();
        assert(wereadTest::destructions == 0 && Runner::diagnostics().cancelledRunning == 1);
        NetworkStartup::shutdown();
        assert(WiFi.getMode() == WIFI_STA);  // Active HTTP still owns its lease.
        if (test == "restart-stress") {
          for (unsigned i = 0; i < 400; ++i) {
            assert(runner.start(Runner::Job::SyncShelf));
            const auto data = Runner::diagnostics();
            assert(data.workers == 1 && data.active == 1 && data.queued == 1 && data.cancelledRunning == 1);
            assert(wereadTest::begins == 1 && wereadTest::peakLive <= 2);
          }
        }
        wereadTest::partialRelease = true;  // Cancelled before its final step.
        wereadTest::releasedSteps = 1;
        waitFor([] { return wereadTest::inCleanup.load(); });
        assert(WiFi.getMode() == WIFI_STA && wereadTest::cleanupSteps == 0 && taskDeletes == 0);
        assert(Runner::diagnostics().cancelledRunning == 1);
        wereadTest::finishCleanup = true;
        if (test == "restart-stress") {
          waitFor([] { return wereadTest::steps == 2; });
          assert(wereadTest::begins == 2 && Runner::diagnostics().cancelledRunning == 0);
          // Only the original running request and the latest queued request execute.
          {
            std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
            assert(wereadTest::inputs.back().id == wereadTest::ids.load());
          }
          finishSuccess(runner);
        } else
          waitFor(wereadIdle);
        assert(wereadTest::cancellations == 1 && wereadTest::cleanupSteps == 1);
      } else if (test == "fifo-full-and-copy") {
        Runner a(renderer), b(renderer), c(renderer);
        WeReadStore::ShelfRecord book;
        std::strcpy(book.bookId, "a");
        assert(a.start(Runner::Job::DownloadBook, &book, {12}));
        std::strcpy(book.bookId, "b");
        std::strcpy(book.title, "owned title");
        assert(b.start(Runner::Job::DownloadBook, &book, {34}, WeReadClient::Operation::ShelfCoverScope::All));
        assert(!c.start(Runner::Job::DownloadBook, &book, {99}));
        assertFailure(c, WeReadClient::Error::Unavailable);
        assert(Runner::diagnostics().queued == Runner::kQueueCapacity && wereadTest::begins == 1);
        a.cancel();  // Cancelled queue entry never begins, frees one slot immediately.
        assert(a.poll() && a.state() == Runner::State::Cancelled);
        a.reset();
        std::strcpy(book.bookId, "c");
        assert(c.start(Runner::Job::DownloadBook, &book, {56}));
        std::strcpy(book.bookId, "caller-mutated");
        std::strcpy(book.title, "caller-mutated");
        wereadTest::releasedSteps = 1;
        waitFor([] { return wereadTest::steps == 2; });
        {
          std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
          assert(wereadTest::inputs.size() == 2);
          const auto& input = wereadTest::inputs.back();
          assert(input.book == "b" && input.title == "owned title" && input.marker == 34 && input.covers);
        }
        wereadTest::finishStep = true;
        waitFor(wereadIdle);
        assert(b.state() == Runner::State::Succeeded && c.state() == Runner::State::Succeeded);
        {
          std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
          assert(wereadTest::inputs.size() == 3 && wereadTest::inputs.back().book == "c");
          assert(wereadTest::inputs.back().marker == 56);
        }
        assert(wereadTest::peakLive <= 3 && wereadTest::cancellations == 0);
        runner.reset();
        b.reset();
        c.reset();
      } else if (test == "cancel-at-complete") {
        // Cancel lands while the final step commits: the result wins, no cleanup step.
        wereadTest::finishCleanup = true;  // A wrong cleanup step must fail, not hang.
        runner.cancel();
        assert(runner.busy() && Runner::diagnostics().cancelledRunning == 1);
        finishSuccess(runner);
        assert(wereadTest::steps == 1 && wereadTest::cancellations == 0 && wereadTest::cleanupSteps == 0);
        std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
        assert(wereadTest::effects.size() == 1);
      } else {
        assert(test == "lease" || test == "create-failure" || test == "allocation-failure");
        finishSuccess(runner);
      }
    }
  }
  assertOnce();
  assert(wereadIdle() && WiFi.getMode() == WIFI_OFF && creations == 1 && wereadCreations == 1 && taskDeletes == 0);
  assert(wereadTest::live == 0 && wereadTest::active == 0 && wereadTest::peakActive == 1);
  assert(Runner::activeJob() == Runner::Job::None);
  std::fflush(nullptr);
  std::_Exit(0);  // Both production workers are intentionally blocked on notifications.
}
