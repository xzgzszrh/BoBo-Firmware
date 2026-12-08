#pragma once

#include <atomic>
#include <cstdint>

// 超省电模式 (SETTINGS.powerSaver) and the user's 临时允许: what NetworkStartup decides for
// every request, and the one question the main loop turns into PowerSaverPromptActivity.
//   - refuses(on): the saver is on and the network was not allowed for this wake.
//   - refused(user): a refused request. A user's (bobo::net::request, a user lease, the UI
//     task, the Wi-Fi picker opening) raises the question; background work stays silent.
//   - takeQuestion(now): true once per raised question; never while allowed, and not within
//     kQuietMs of a 取消 (a page retrying on a timer must not keep asking).
//   - allow(): 临时允许, until expire(): the next lock or sleep, or the setting changing.
// Any task may refuse and expire; the main loop asks and answers.
namespace saver {

inline constexpr uint32_t kQuietMs = 60000;

class Permit {
 public:
  bool refuses(const bool on) const { return on && !allowed_.load(); }
  void refused(const bool user) {
    if (user) asked_.store(true);
  }
  bool takeQuestion(const uint32_t now) {
    if (!asked_.exchange(false) || allowed_.load()) return false;
    return !quiet_.load() || now - dismissedAt_.load() >= kQuietMs;
  }
  void allow() {
    allowed_.store(true);
    asked_.store(false);
  }
  void dismissed(const uint32_t now) {
    dismissedAt_.store(now);
    quiet_.store(true);
    asked_.store(false);
  }
  void expire() {
    allowed_.store(false);
    asked_.store(false);
    quiet_.store(false);
  }
  bool allowed() const { return allowed_.load(); }

 private:
  std::atomic<bool> allowed_{false};
  std::atomic<bool> asked_{false};
  std::atomic<bool> quiet_{false};
  std::atomic<uint32_t> dismissedAt_{0};
};

}  // namespace saver
