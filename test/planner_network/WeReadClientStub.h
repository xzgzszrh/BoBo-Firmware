#pragma once

#include <Runtime.h>
#include <WeReadStore.h>

namespace wereadTest {
inline std::atomic<bool> failBegin{false};
inline std::atomic<unsigned> begins{0}, steps{0}, cancellations{0}, cleanupSteps{0}, destructions{0}, resets{0};
inline std::atomic<unsigned> ids{0}, live{0}, peakLive{0}, active{0}, peakActive{0}, releasedSteps{0};
inline std::atomic<bool> inStep{false}, inCleanup{false}, finishStep{false}, finishCleanup{false};
// A step released through releasedSteps (not finishStep) reports progress, so
// the operation is still unfinished when that step returns.
inline std::atomic<bool> partialRelease{false};
inline std::mutex recordsMutex;
struct Input {
  unsigned id;
  std::string book, title;
  unsigned marker;
  bool covers;
};
inline std::vector<Input> inputs;
inline std::vector<unsigned> effects;
inline void recordPeak(std::atomic<unsigned>& peak, unsigned value) {
  auto old = peak.load();
  while (old < value && !peak.compare_exchange_weak(old, value)) {
  }
}
}  // namespace wereadTest

class WeReadClient {
 public:
  enum class Error { Ok, Protocol, Unavailable, OutOfMemory };
  struct DownloadOptions {
    unsigned marker = 0;
  };
  class Operation {
   public:
    enum class Kind { Sync, Detail, Download };
    enum class ProgressStage { Chapters };
    enum class ShelfCoverScope { None, All };
    enum class Event {
      None,
      QrReady,
      Authenticated,
      DetailReady,
      ChapterRangeReady,
      ChapterComplete,
      Complete,
      Cancelled,
      Failed
    };
    Operation() : id_(++wereadTest::ids) { wereadTest::recordPeak(wereadTest::peakLive, ++wereadTest::live); }
    ~Operation() {
      assert(!active_);
      --wereadTest::live;
      ++wereadTest::destructions;
    }
    bool beginLogin() { return begin(Kind::Sync, nullptr, {}, ShelfCoverScope::None); }
    bool begin(Kind kind, const WeReadStore::ShelfRecord* book, DownloadOptions options, ShelfCoverScope covers) {
      assert(currentTask == reinterpret_cast<void*>(2) && !begun_);
      begun_ = true;
      ++wereadTest::begins;
      {
        std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
        wereadTest::inputs.push_back(
            {id_, book ? book->bookId : "", book ? book->title : "", options.marker, covers == ShelfCoverScope::All});
      }
      if (wereadTest::failBegin || (kind != Kind::Sync && !book)) {
        error_ = Error::Protocol;
        return false;
      }
      active_ = true;
      wereadTest::recordPeak(wereadTest::peakActive, ++wereadTest::active);
      return true;
    }
    Event step() {
      assert(active_ && currentTask == reinterpret_cast<void*>(2) && WiFi.status() == WL_CONNECTED);
      if (cancelled_) {
        wereadTest::inCleanup = true;
        waitFor([] { return wereadTest::finishCleanup.load(); });
        assert(WiFi.status() == WL_CONNECTED);
        ++wereadTest::cleanupSteps;
        return Event::Cancelled;
      }
      const unsigned ordinal = ++wereadTest::steps;
      wereadTest::inStep = true;
      waitFor([&] { return wereadTest::finishStep.load() || wereadTest::releasedSteps >= ordinal; });
      assert(WiFi.status() == WL_CONNECTED);
      std::lock_guard<std::mutex> lock(wereadTest::recordsMutex);
      wereadTest::effects.push_back(id_);
      return wereadTest::partialRelease && !wereadTest::finishStep ? Event::ChapterComplete : Event::Complete;
    }
    void cancel() {
      assert(active_ && !cancelled_);
      cancelled_ = true;
      ++wereadTest::cancellations;
    }
    void reset() {
      assert(currentTask == reinterpret_cast<void*>(2));
      if (active_) {
        --wereadTest::active;
        active_ = false;
      }
      ++wereadTest::resets;
    }
    const char* qrUrl() const { return ""; }
    const char* finalPath() const { return "/completed"; }
    Error error() const { return error_; }
    ProgressStage progressStage() const { return ProgressStage::Chapters; }
    uint32_t progressCompleted() const { return 0; }
    uint32_t progressTotal() const { return 1; }
    static unsigned progressDecile(uint32_t completed, uint32_t total) { return total ? completed * 10 / total : 0; }

   private:
    const unsigned id_;
    bool begun_ = false, active_ = false, cancelled_ = false;
    Error error_ = Error::Ok;
  };
};
