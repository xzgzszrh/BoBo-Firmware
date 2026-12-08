#pragma once

// The event-driven firmware loop's "nearest deadline" (BOBO_EVENT_LOOP=1, src/main.cpp loop()).
// A pass collects the times at which one of its own timers falls due (auto-sleep,
// the power-saving entry, the display park, the caption poll ...); at the end of the pass the loop waits in
// bobo::input::poll() until the nearest of them - at most `capMs`, the service period of the modules that are
// still polled once per pass (the fixed loop's 10 ms, 50 ms when idle) - or until an input line moves.
// Portable: no platform types, millis()-style wrap-safe uint32_t stamps. The host simulation
// (test/event_loop_sim) runs this class.
//
// A due time at or before the pass start was handled by that pass's own check (every check runs after the pass
// started), so at() ignores it: a timer whose check does not re-arm it (the display park once parked, a
// condition that is not met) can never make the loop spin. A due time that falls inside the pass, after its
// check ran, gives one immediate extra pass.

#include <cstdint>

namespace loopdeadline {

class Deadline {
 public:
  explicit Deadline(uint32_t passStart) : start_(passStart) {}

  // A timer of this pass falls due at absolute time `when` (ignored if not after the pass start).
  void at(uint32_t when) {
    if (static_cast<int32_t>(when - start_) <= 0) return;
    if (!armed_ || static_cast<int32_t>(when - due_) < 0) {
      due_ = when;
      armed_ = true;
    }
  }
  // A periodic job last run at `last`.
  void every(uint32_t last, uint32_t period) { at(last + period); }
  // Two conditions that must both hold: due at the later of the two times.
  void atLater(uint32_t a, uint32_t b) { at(static_cast<int32_t>(a - b) > 0 ? a : b); }

  bool armed() const { return armed_; }
  uint32_t due() const { return due_; }

  // Milliseconds to wait at `now` (the end of the pass): until the nearest due time, at most capMs; 0 = run the
  // next pass at once.
  uint32_t waitMs(uint32_t now, uint32_t capMs) const {
    if (!armed_) return capMs;
    const int32_t left = static_cast<int32_t>(due_ - now);
    if (left <= 0) return 0;
    return static_cast<uint32_t>(left) < capMs ? static_cast<uint32_t>(left) : capMs;
  }

 private:
  uint32_t start_;
  uint32_t due_ = 0;
  bool armed_ = false;
};

}  // namespace loopdeadline
