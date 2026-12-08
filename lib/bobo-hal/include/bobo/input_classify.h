// bobo-hal: portable input classification for event-queue backends (SiFli, host) - <bobo/input.h> event layer.
//
// A driver reports what it saw: Key Press/Release (debounced), Touch Down/Move/Up, Usb/Lid On/Off. These
// classes add what the event layer promises on top, with no platform types, no allocation and no locks:
//   KeyClassifier    the per-key KeyPolicy: Short right after Press for keys without a long-press binding
//                    (longMs == 0), else Short on an early Release / Long at longMs / Repeat every repeatMs.
//   TouchClassifier  Tap / LongPress / Swipe from one contact, with InputManager's thresholds (tap slop,
//                    release slop = swipe distance - 1, swipe within 700 ms, long press 500 ms stationary).
//   EventPump        the poll() of an event-queue backend: pops raw events from the backend's queue, runs
//                    both classifiers, returns raw + derived events in order and wakes up by itself when a
//                    Long / Repeat / LongPress falls due. The backend gives it two callables:
//                      bool recv(Event& raw, uint32_t waitMs)   its queue (kForever = no limit, 0 = no wait)
//                      uint32_t now()                           bobo::os::now_ms()
//                    SiFli: recv = bobo::os::queue_recv on the queue its touch thread / button callbacks fill.
// Not used by the ESP32 backend (InputManager classifies there), so it adds nothing to that firmware.
#pragma once

#include <bobo/input.h>

#include <cstdint>
#include <cstdlib>

namespace bobo::input {

// Wrap-safe "a is at or after b" for millisecond stamps.
inline bool reached(uint32_t now, uint32_t at) { return static_cast<int32_t>(now - at) >= 0; }
inline uint32_t msUntil(uint32_t now, uint32_t at) { return reached(now, at) ? 0 : at - now; }

class KeyClassifier {
 public:
  KeyClassifier() {
    for (auto& p : policy_) p = KeyPolicy{};
  }
  void setPolicy(uint8_t key, KeyPolicy p) {
    if (key < kKeyCount) policy_[key] = p;
  }
  KeyPolicy policy(uint8_t key) const { return key < kKeyCount ? policy_[key] : KeyPolicy{}; }

  // A raw Key Press/Release; writes what to report, raw event first, into out[0..1]. Returns the count.
  uint8_t feed(const Event& raw, Event out[2]) {
    out[0] = raw;
    if (raw.kind != Kind::Key || raw.code >= kKeyCount) return 1;
    State& s = state_[raw.code];
    const KeyPolicy p = policy_[raw.code];
    if (raw.action == Action::Press) {
      s.downAt = raw.tMs;
      if (p.longMs == 0) {
        s.phase = Phase::Done;  // short already reported; the release is just a release
        out[1] = derived(raw, Action::Short, raw.tMs, 0);
        return 2;
      }
      s.phase = Phase::WaitLong;
      s.nextAt = raw.tMs + p.longMs;
      return 1;
    }
    if (raw.action == Action::Release) {
      const uint32_t held = raw.tMs - s.downAt;
      out[0].durationMs = held;
      const bool shortPress = s.phase == Phase::WaitLong;
      s.phase = Phase::Up;
      if (shortPress) {
        out[1] = derived(raw, Action::Short, raw.tMs, held);
        return 2;
      }
    }
    return 1;
  }

  // One Long/Repeat that is due at `now` (call until false). tMs = when it fell due.
  bool due(uint32_t now, Event& out) {
    for (uint8_t k = 0; k < kKeyCount; ++k) {
      State& s = state_[k];
      if ((s.phase != Phase::WaitLong && s.phase != Phase::Repeating) || !reached(now, s.nextAt)) continue;
      const KeyPolicy p = policy_[k];
      Event e;
      e.kind = Kind::Key;
      e.code = k;
      out = derived(e, s.phase == Phase::WaitLong ? Action::Long : Action::Repeat, s.nextAt, s.nextAt - s.downAt);
      if (p.repeatMs > 0) {
        s.phase = Phase::Repeating;
        s.nextAt += p.repeatMs;
      } else {
        s.phase = Phase::Done;
      }
      return true;
    }
    return false;
  }

  // Milliseconds from `now` until the next Long/Repeat (kForever: none pending).
  uint32_t nextDueMs(uint32_t now) const {
    uint32_t best = kForever;
    for (const State& s : state_) {
      if (s.phase != Phase::WaitLong && s.phase != Phase::Repeating) continue;
      const uint32_t d = msUntil(now, s.nextAt);
      if (d < best) best = d;
    }
    return best;
  }

 private:
  enum class Phase : uint8_t { Up, WaitLong, Repeating, Done };
  struct State {
    uint32_t downAt = 0, nextAt = 0;
    Phase phase = Phase::Up;
  };
  static Event derived(const Event& from, Action a, uint32_t t, uint32_t held) {
    Event e = from;
    e.action = a;
    e.tMs = t;
    e.durationMs = held;
    e.flags = static_cast<uint8_t>(e.flags | kDerived);
    return e;
  }
  KeyPolicy policy_[kKeyCount];
  State state_[kKeyCount];
};

class TouchClassifier {
 public:
  struct Config {
    int tapSlopPx = 28;          // stationary: within this a hold can become a LongPress
    int swipeMinPx = 60;         // travel that makes a Swipe; a Tap must stay below it
    uint32_t swipeMaxMs = 700;   // a Swipe is quicker than this
    uint32_t longPressMs = 500;  // stationary hold -> LongPress (while still down); then no Tap on lift
  };
  TouchClassifier() = default;
  explicit TouchClassifier(const Config& c) : cfg_(c) {}
  void setConfig(const Config& c) { cfg_ = c; }
  const Config& config() const { return cfg_; }

  // A raw Touch Down/Move/Up; out[0] = the raw event (Up gets durationMs), out[1] = Tap or Swipe on Up.
  uint8_t feed(const Event& raw, Event out[2]) {
    out[0] = raw;
    if (raw.kind != Kind::Touch || raw.code != 0) return 1;
    if (raw.action == Action::Down) {
      down_ = true;
      sx_ = lx_ = raw.x;
      sy_ = ly_ = raw.y;
      t0_ = raw.tMs;
      moved_ = releaseMoved_ = longFired_ = false;
      return 1;
    }
    if (!down_) return 1;
    lx_ = raw.x;
    ly_ = raw.y;
    const int adx = std::abs(lx_ - sx_), ady = std::abs(ly_ - sy_);
    if (adx > cfg_.tapSlopPx || ady > cfg_.tapSlopPx) moved_ = true;
    if (adx > cfg_.swipeMinPx - 1 || ady > cfg_.swipeMinPx - 1) releaseMoved_ = true;
    if (raw.action != Action::Up) return 1;
    down_ = false;
    const uint32_t held = raw.tMs - t0_;
    out[0].durationMs = held;
    Event g = raw;
    g.x = static_cast<int16_t>(sx_);
    g.y = static_cast<int16_t>(sy_);
    g.x2 = static_cast<int16_t>(lx_);
    g.y2 = static_cast<int16_t>(ly_);
    g.durationMs = held;
    g.flags = static_cast<uint8_t>(g.flags | kDerived);
    if (held <= cfg_.swipeMaxMs && (adx >= cfg_.swipeMinPx || ady >= cfg_.swipeMinPx)) {
      g.action = Action::Swipe;
    } else if (!releaseMoved_ && !longFired_) {
      g.action = Action::Tap;
    } else {
      return 1;
    }
    out[1] = g;
    return 2;
  }

  bool due(uint32_t now, Event& out) {
    if (!down_ || moved_ || longFired_ || !reached(now, t0_ + cfg_.longPressMs)) return false;
    longFired_ = true;
    out = Event{};
    out.kind = Kind::Touch;
    out.action = Action::LongPress;
    out.tMs = t0_ + cfg_.longPressMs;
    out.x = static_cast<int16_t>(sx_);
    out.y = static_cast<int16_t>(sy_);
    out.durationMs = cfg_.longPressMs;
    out.flags = kDerived;
    return true;
  }

  uint32_t nextDueMs(uint32_t now) const {
    if (!down_ || moved_ || longFired_) return kForever;
    return msUntil(now, t0_ + cfg_.longPressMs);
  }

 private:
  Config cfg_{};
  bool down_ = false, moved_ = false, releaseMoved_ = false, longFired_ = false;
  int sx_ = 0, sy_ = 0, lx_ = 0, ly_ = 0;
  uint32_t t0_ = 0;
};

class EventPump {
 public:
  KeyClassifier keys;
  TouchClassifier touch;

  template <class Recv, class Now>
  bool poll(Event& e, uint32_t waitMs, Recv&& recv, Now&& now) {
    if (take(e)) return true;
    const uint32_t start = now();
    for (;;) {
      const uint32_t t = now();
      if (keys.due(t, e) || touch.due(t, e)) return true;
      const uint32_t spent = t - start;
      uint32_t left = waitMs == kForever ? kForever : (spent >= waitMs ? 0 : waitMs - spent);
      const uint32_t classify = keys.nextDueMs(t) < touch.nextDueMs(t) ? keys.nextDueMs(t) : touch.nextDueMs(t);
      const bool classifyFirst = classify < left;
      if (classifyFirst) left = classify;
      Event raw;
      if (recv(raw, left)) {
        Event out[2];
        const uint8_t n = raw.kind == Kind::Touch ? touch.feed(raw, out) : keys.feed(raw, out);
        for (uint8_t i = 1; i < n; ++i) put(out[i]);
        e = out[0];
        return true;
      }
      if (!classifyFirst) return false;  // the caller's wait is over and nothing is due
    }
  }

  // ms until a classifier needs poll() although no raw event comes (kForever: none)
  uint32_t nextDueMs(uint32_t now) const {
    const uint32_t a = keys.nextDueMs(now), b = touch.nextDueMs(now);
    return count_ ? 0 : (a < b ? a : b);
  }

 private:
  static constexpr uint8_t kSlots = 4;
  void put(const Event& e) {
    if (count_ == kSlots) return;  // cannot happen: at most one derived event per raw event
    out_[(head_ + count_) % kSlots] = e;
    ++count_;
  }
  bool take(Event& e) {
    if (!count_) return false;
    e = out_[head_];
    head_ = static_cast<uint8_t>((head_ + 1) % kSlots);
    --count_;
    return true;
  }
  Event out_[kSlots];
  uint8_t head_ = 0, count_ = 0;
};

}  // namespace bobo::input
