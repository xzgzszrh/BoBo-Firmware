#pragma once
#include <cstdint>

// Main-loop state only. Bound the backlog to one page and keep the newest
// direction, so a burst cannot advance through unread pages after release.
class PageTurnBackpressure {
 public:
  bool enqueue(int direction, uint32_t now) {
    const bool crowded = pending_ != 0;
    pending_ = direction > 0 ? 1 : -1;
    if (crowded && (!hintShown_ || now - lastHint_ >= 2000)) {
      hintShown_ = true;
      lastHint_ = now;
      return true;
    }
    return false;
  }
  int take() {
    const int result = pending_;
    pending_ = 0;
    return result;
  }
  bool pending() const { return pending_ != 0; }
  void clear() { pending_ = 0; }

 private:
  int8_t pending_ = 0;
  uint32_t lastHint_ = 0;
  bool hintShown_ = false;
};
