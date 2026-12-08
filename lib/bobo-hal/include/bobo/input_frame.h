// bobo-hal: EventFrame - the frame layer of <bobo/input.h> built from events (portable; SiFli and host).
//
// MappedInputManager and the firmware loop read input per pass: update(), then one-shot edges and levels
// (the HalGPIO / InputManager contract the ESP32 firmware has always had). A backend with a real event
// queue (SiFli: touch thread + button callbacks) uses EventFrame as its `Device`: events reach it through
// dispatch() (the loop's poll()) and update() (drains the rest with poll(e, 0)), and every query answers
// with the same rules InputManager uses on ESP32:
//   - one-shot edges are cleared at the start of each update(); at most one edge per key and one touch
//     Down/Up per pass - a second edge for the same key/contact stays queued for the next pass (so a quick
//     press+release still gives MappedInputManager a press frame and then a release frame; nextSampleMs()
//     returns 0 meanwhile, so the loop runs that next pass at once)
//   - held time = first press of a chord .. its last release (getHeldTime), the power key separately
//   - touch: tap = release that moved less than the swipe distance and was not suppressed (position = the
//     touch-down point); swipe = release within 700 ms that travelled >= swipe distance; long press fires
//     once while a stationary contact is held 500 ms; suppressTouchContact() hides the rest of the contact
//     and clears itself on the first pass after the release
//   - Home key (BTN_HOME): press edge, tap on release if no long fired, long press at 700 ms while held
//   - no debounce here: a driver reports debounced Press/Release (SiFli button service, touch IRQ)
// Derived events (Short/Long/Repeat/Tap/LongPress/Swipe, flags & kDerived) and Wake are ignored: the frame
// re-derives what it needs from Press/Release/Down/Move/Up.
// No allocation, no locks: one EventFrame, used by the loop task only (post() from other tasks goes through
// the backend's queue, never into the frame directly).
#pragma once

#include <bobo/input.h>
#include <bobo/input_classify.h>
#include <bobo/os.h>

#include <cstdint>
#include <cstdlib>

namespace bobo::input {

struct SourceFrame {
  uint8_t physical, other, previousOther;
  bool supported, reliable, pending, systemTouch;
};

enum class WakeupReason : uint8_t { PowerButton, AfterFlash, AfterUSBPower, Other };

inline constexpr uint8_t kNoKey = 0xff;  // EventFrame::Config key-role fields: not used

class EventFrame {
 public:
  struct Config {
    Caps caps{};
    TouchClassifier::Config touch{};
    uint32_t homeLongMs = 700;
    uint32_t heldSampleMs = 10;  // nextSampleMs() while something is held (getHeldTime thresholds)
    // Board key roles - how a board without some keys reaches their roles (the SiFli default is
    // boardKeyMapSifliGyd7n6() below; kNoKey = off). Codes are the BTN_* the backend posts the physical key as.
    // sharedConfirmPowerKey: a key that is both Confirm and Power, with InputManager::updateConfirmPowerHold()'s
    //   rules (ESP32 boards that wire the two together): after setSharedConfirmPowerShortPressEmitsPower(true)
    //   (main.cpp: shortPwrBtn == Sleep) it is the power key; otherwise a release before confirmPowerHoldMs is a
    //   Confirm click (press and release in one pass) and a longer hold is the power key from then on, its held
    //   time counted from the press (the power key's long press: power-off prompt, off).
    // longRoleKey / longRole: a key whose hold is another role. Released before longRoleMs it is a click of its
    //   own role (so no press edge before the release); held to longRoleMs it is `longRole`, pressed until the
    //   key is released. Part of a chord (another key pressed before its decision, or already down when it is
    //   pressed) it is its own role from its press until its release (Up + Down: the arc quick menu).
    uint8_t sharedConfirmPowerKey = kNoKey;
    uint32_t confirmPowerHoldMs = 400;  // InputManager::CONFIRM_POWER_HOLD_MS
    uint8_t longRoleKey = kNoKey;
    uint8_t longRole = kNoKey;
    uint32_t longRoleMs = 500;
  };

  void configure(const Config& c) { cfg_ = c; }
  const Config& config() const { return cfg_; }
  void setWakeupReason(WakeupReason r) { wake_ = r; }

  // ---- feeding -------------------------------------------------------------------------------------------
  // An event poll() returned (dispatch()); applied at the next update(). False: the frame's queue was full
  // (the event is dropped and counted).
  bool push(const Event& e) {
    if (e.kind == Kind::None || e.kind == Kind::Wake || (e.flags & kDerived)) return true;
    if (count_ == kSlots) {
      ++dropped_;
      return false;
    }
    q_[(head_ + count_) % kSlots] = e;
    ++count_;
    return true;
  }
  // One pass: everything poll() has, then latch at now_ms().
  void update() {
    Event e;
    while (count_ < kSlots && poll(e, 0)) push(e);
    latch(os::now_ms());
  }
  // One pass at `now` from what push() queued (tests and simulations with their own clock).
  void latch(uint32_t now) {
    now_ = now;
    pressed_ = released_ = 0;
    touchPressedEvt_ = touchReleasedEvt_ = longPressEvt_ = false;
    homePressEvt_ = homeTapEvt_ = homeLongEvt_ = false;
    usbChanged_ = lidChanged_ = false;
    if (!touchDown_) suppressed_ = longFired_ = false;  // InputManager::serviceTouch(): contact over
    bool touchEdge = false;
    while (count_) {
      const Event& e = q_[head_];
      if (e.kind == Kind::Key) {
        const uint8_t bit = e.code < 8 ? static_cast<uint8_t>(1u << e.code) : 0;
        if (e.code == BTN_HOME ? (homePressEvt_ || homeTapEvt_ || homeEdge_) : ((pressed_ | released_) & bit)) break;
        applyKey(e);
      } else if (e.kind == Kind::Touch) {
        const bool edge = e.action == Action::Down || e.action == Action::Up;
        if (edge && touchEdge) break;
        touchEdge = touchEdge || edge;
        applyTouch(e);
      } else if (e.kind == Kind::Usb) {
        const bool on = e.action == Action::On;
        usbChanged_ = usbChanged_ || on != usb_;
        usb_ = on;
      } else if (e.kind == Kind::Lid) {
        const bool closed = e.action == Action::On;
        lidChanged_ = lidChanged_ || closed != lid_;
        lid_ = closed;
      }
      head_ = static_cast<uint8_t>((head_ + 1) % kSlots);
      --count_;
    }
    homeEdge_ = false;
    if (devDown_ && reached(now, devReleaseAt_)) {
      Event r;
      r.tMs = now;
      r.kind = Kind::Key;
      r.action = Action::Release;
      r.code = devKey_;
      if (!((pressed_ | released_) & (1u << devKey_))) {
        applyKey(r);
        devDown_ = false;
      }
    }
    if (touchDown_ && !moved_ && !longFired_ && !suppressed_ && reached(now, down_.t + cfg_.touch.longPressMs)) {
      longFired_ = true;
      longPressEvt_ = true;
    }
    if (homeDown_ && !homeLongFired_ && reached(now, homeDownAt_ + cfg_.homeLongMs)) {
      homeLongFired_ = true;
      homeLongEvt_ = true;
    }
    if (sharedDown_ && !sharedLong_ && reached(now, sharedAt_ + cfg_.confirmPowerHoldMs) &&
        !((pressed_ | released_) & (1u << BTN_POWER))) {
      sharedLong_ = true;
      pressRole(BTN_POWER, sharedAt_);  // held time from the press (InputManager: powerButtonPressStart)
    }
    if (roleDown_ && !roleLong_ && !rolePlain_ && cfg_.longRole < 8 && reached(now, roleAt_ + cfg_.longRoleMs) &&
        !((pressed_ | released_) & (1u << cfg_.longRole))) {
      roleLong_ = true;
      pressRole(cfg_.longRole, roleAt_ + cfg_.longRoleMs);
    }
  }
  // How soon the next pass is needed without a new event (kForever: none).
  uint32_t nextSampleMs() const {
    if (count_) return 0;
    uint32_t best = kForever;
    if (keysDown_ || touchDown_ || homeDown_ || sharedDown_ || roleDown_) best = cfg_.heldSampleMs;
    if (devDown_) {
      const uint32_t d = msUntil(now_, devReleaseAt_);
      if (d < best) best = d;
    }
    return best;
  }
  uint32_t dropped() const { return dropped_; }

  // ---- the HalGPIO surface ---------------------------------------------------------------------------------
  void begin() {}
  bool isPressed(uint8_t k) const { return k < 8 && (keysDown_ & (1u << k)); }
  bool wasPressed(uint8_t k) const { return k < 8 && (pressed_ & (1u << k)); }
  bool wasReleased(uint8_t k) const { return k < 8 && (released_ & (1u << k)); }
  bool wasAnyPressed() const { return pressed_ != 0; }
  bool wasAnyReleased() const { return released_ != 0; }
  SourceFrame buttonSources() const {
    return {static_cast<uint8_t>(keysDown_ & 0x7f), 0, 0, true, true, count_ != 0,
            homeDown_ || touchDown_ || wasTouchActivity()};
  }
  unsigned long getHeldTime() const { return keysDown_ ? now_ - chordStart_ : chordEnd_ - chordStart_; }
  unsigned long getPowerButtonHeldTime() const {
    return isPressed(BTN_POWER) ? now_ - powerStart_ : powerEnd_ - powerStart_;
  }
  bool rawInputActive() const { return count_ != 0; }
  bool hasTouch() const { return cfg_.caps.touch; }
  bool hasHomeKey() const { return cfg_.caps.homeKey; }
  bool hasEdgeSideButtons() const { return cfg_.caps.edgeSideButtons; }
  bool wasHomeKeyPressed() const { return homePressEvt_; }
  bool wasHomeKeyTapped() const { return homeTapEvt_; }
  bool wasHomeKeyLongPressed() const { return homeLongEvt_; }
  bool wasCapacitivePagePressed() const { return false; }
  bool isCapacitivePagePressed(uint8_t) const { return false; }
  bool wasTouchTap(float& nx, float& ny) const {
    if (!touchReleasedEvt_ || suppressed_ || releaseMoved_) return false;
    norm(down_.x, down_.y, nx, ny);
    return true;
  }
  bool wasTouchDown(float& nx, float& ny) const {
    if (!touchPressedEvt_) return false;
    norm(down_.x, down_.y, nx, ny);
    return true;
  }
  bool wasTouchReleased() const { return touchReleasedEvt_ && !suppressed_; }
  // The rest of InputManager's touch surface that freeink-sdk FreeInkUIInputManager.h (snapshotFrom) reads:
  // TouchPoint has InputManager::TouchPoint's fields (x, y panel-native = the latest sample of the contact,
  // valid while it is down).
  struct TouchPoint {
    bool valid;
    uint16_t x;
    uint16_t y;
    unsigned long timestamp;
  };
  TouchPoint getTouchPoint() const {
    return {touchDown_, static_cast<uint16_t>(last_.x < 0 ? 0 : last_.x), static_cast<uint16_t>(last_.y < 0 ? 0 : last_.y),
            last_.t};
  }
  bool isTouchPressed() const { return touchDown_; }
  bool wasTouchPressed() const { return touchPressedEvt_; }
  bool wasTouchPressedAt(float& nx, float& ny) const { return wasTouchDown(nx, ny); }
  bool isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const {
    if (!touchDown_ || moved_ || suppressed_) return false;
    norm(down_.x, down_.y, nx, ny);
    heldMs = now_ - down_.t;
    return true;
  }
  bool isTouchHeldAt(float& nx, float& ny) const {
    if (!touchDown_ || suppressed_) return false;
    norm(last_.x, last_.y, nx, ny);
    return true;
  }
  bool wasTouchLongPress(float& nx, float& ny) const {
    if (!longPressEvt_) return false;
    norm(down_.x, down_.y, nx, ny);
    return true;
  }
  void suppressTouchContact() {
    if (touchDown_ || touchReleasedEvt_) suppressed_ = true;
  }
  unsigned long lastTouchHeldMs() const { return lastHeldMs_; }
  bool wasSwipe(float& nxs, float& nys, float& nxe, float& nye) const {
    if (!touchReleasedEvt_ || suppressed_ || lastHeldMs_ > cfg_.touch.swipeMaxMs) return false;
    const int adx = std::abs(last_.x - down_.x), ady = std::abs(last_.y - down_.y);
    if (adx < cfg_.touch.swipeMinPx && ady < cfg_.touch.swipeMinPx) return false;
    norm(down_.x, down_.y, nxs, nys);
    norm(last_.x, last_.y, nxe, nye);
    return true;
  }
  bool wasTouchActivity() const {
    return touchPressedEvt_ || touchReleasedEvt_ || (!touchDown_ && (homePressEvt_ || homeTapEvt_ || homeLongEvt_));
  }
  bool isUsbConnected() const { return usb_; }
  bool wasUsbStateChanged() const { return usbChanged_; }
  bool isLidClosed() const { return lid_; }
  bool wasLidChanged() const { return lidChanged_; }
  void setSharedConfirmPowerShortPressEmitsPower(bool on) { sharedConfirmPower_ = on; }
  bool verifyPowerButtonWakeup() { return true; }
  bool coldBootImpliesPowerButton() const { return false; }
  WakeupReason getWakeupReason() const { return wake_; }
  void devPress(uint8_t k, uint32_t holdMs) {
    if (k >= 7) return;
    Event p;
    p.tMs = now_;
    p.kind = Kind::Key;
    p.action = Action::Press;
    p.code = k;
    p.flags = kInjected;
    push(p);
    devDown_ = true;
    devKey_ = k;
    devReleaseAt_ = now_ + holdMs;
  }

 private:
  static constexpr uint8_t kSlots = 32;
  struct Point {
    int x = 0, y = 0;
    uint32_t t = 0;
  };
  void applyKey(const Event& e) {
    if (e.action != Action::Press && e.action != Action::Release) return;
    if (e.code == BTN_HOME) {
      homeEdge_ = true;
      if (e.action == Action::Press) {
        homeDown_ = true;
        homeDownAt_ = e.tMs;
        homeLongFired_ = false;
        homePressEvt_ = true;
      } else if (homeDown_) {
        homeDown_ = false;
        if (!homeLongFired_) homeTapEvt_ = true;
      }
      return;
    }
    if (e.code >= 8) return;
    if (e.code == cfg_.sharedConfirmPowerKey) {
      if (e.action == Action::Press) {
        if (sharedDown_) return;
        sharedDown_ = true;
        sharedAt_ = e.tMs;
        sharedLong_ = sharedConfirmPower_;
        if (sharedLong_) pressRole(BTN_POWER, e.tMs);
      } else if (sharedDown_) {
        sharedDown_ = false;
        if (sharedLong_) releaseRole(BTN_POWER, e.tMs);
        else clickRole(BTN_CONFIRM, sharedAt_, e.tMs);
      }
      return;
    }
    if (e.code == cfg_.longRoleKey && cfg_.longRole < 8) {
      if (e.action == Action::Press) {
        if (roleDown_) return;
        roleDown_ = true;
        roleAt_ = e.tMs;
        roleLong_ = false;
        // Pressed while another key is down: a chord (Up + Down = the arc quick menu) - its own role at once.
        rolePlain_ = keysDown_ != 0;
        if (rolePlain_) pressRole(e.code, e.tMs);
      } else if (roleDown_) {
        roleDown_ = false;
        if (roleLong_) releaseRole(cfg_.longRole, e.tMs);
        else if (rolePlain_) releaseRole(e.code, e.tMs);
        else clickRole(e.code, roleAt_, e.tMs);
      }
      return;
    }
    // Another key while the long-role key waits for its decision: a chord - the role key is its own role, pressed
    // since its own press (no long role for this hold).
    if (e.action == Action::Press && roleDown_ && !roleLong_ && !rolePlain_ && cfg_.longRole < 8) {
      rolePlain_ = true;
      pressRole(cfg_.longRoleKey, roleAt_);
    }
    if (e.action == Action::Press) pressRole(e.code, e.tMs);
    else releaseRole(e.code, e.tMs);
  }
  void pressRole(uint8_t code, uint32_t t) {
    const uint8_t bit = static_cast<uint8_t>(1u << code);
    if (keysDown_ & bit) return;
    if (!keysDown_) chordStart_ = t;
    keysDown_ |= bit;
    pressed_ |= bit;
    if (code == BTN_POWER) powerStart_ = t;
  }
  void releaseRole(uint8_t code, uint32_t t) {
    const uint8_t bit = static_cast<uint8_t>(1u << code);
    if (!(keysDown_ & bit)) return;
    keysDown_ &= static_cast<uint8_t>(~bit);
    released_ |= bit;
    if (!keysDown_) chordEnd_ = t;
    if (code == BTN_POWER) powerEnd_ = t;
  }
  // A momentary role: its press and release edges in the same pass (InputManager's Confirm click).
  void clickRole(uint8_t code, uint32_t pressedAt, uint32_t t) {
    const uint8_t bit = static_cast<uint8_t>(1u << code);
    pressed_ |= bit;
    released_ |= bit;
    if (!keysDown_) {
      chordStart_ = pressedAt;
      chordEnd_ = t;
    }
  }
  void applyTouch(const Event& e) {
    if (e.code != 0) return;
    if (e.action == Action::Down) {
      if (touchDown_) return;
      touchDown_ = true;
      touchPressedEvt_ = true;
      down_ = last_ = {e.x, e.y, e.tMs};
      moved_ = releaseMoved_ = false;
      return;
    }
    if (!touchDown_ || (e.action != Action::Move && e.action != Action::Up)) return;
    last_ = {e.x, e.y, e.tMs};
    const int adx = std::abs(last_.x - down_.x), ady = std::abs(last_.y - down_.y);
    if (adx > cfg_.touch.tapSlopPx || ady > cfg_.touch.tapSlopPx) moved_ = true;
    if (adx > cfg_.touch.swipeMinPx - 1 || ady > cfg_.touch.swipeMinPx - 1) releaseMoved_ = true;
    if (e.action == Action::Up) {
      touchDown_ = false;
      touchReleasedEvt_ = true;
      lastHeldMs_ = e.tMs - down_.t;
    }
  }
  void norm(int x, int y, float& nx, float& ny) const {
    const float w = cfg_.caps.touchWidth > 1 ? static_cast<float>(cfg_.caps.touchWidth - 1) : 1.0f;
    const float h = cfg_.caps.touchHeight > 1 ? static_cast<float>(cfg_.caps.touchHeight - 1) : 1.0f;
    const auto clamp01 = [](float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
    nx = clamp01(static_cast<float>(x) / w);
    ny = clamp01(static_cast<float>(y) / h);
  }

  Config cfg_{};
  Event q_[kSlots];
  uint8_t head_ = 0, count_ = 0;
  uint32_t dropped_ = 0;
  uint32_t now_ = 0;
  uint8_t keysDown_ = 0, pressed_ = 0, released_ = 0;
  uint32_t chordStart_ = 0, chordEnd_ = 0, powerStart_ = 0, powerEnd_ = 0;
  bool touchDown_ = false, touchPressedEvt_ = false, touchReleasedEvt_ = false, longPressEvt_ = false;
  bool moved_ = false, releaseMoved_ = false, longFired_ = false, suppressed_ = false;
  Point down_{}, last_{};
  uint32_t lastHeldMs_ = 0;
  bool homeDown_ = false, homeEdge_ = false, homePressEvt_ = false, homeTapEvt_ = false, homeLongEvt_ = false;
  bool homeLongFired_ = false;
  uint32_t homeDownAt_ = 0;
  bool usb_ = false, usbChanged_ = false, lid_ = false, lidChanged_ = false;
  bool sharedConfirmPower_ = false;
  bool sharedDown_ = false, sharedLong_ = false, roleDown_ = false, roleLong_ = false, rolePlain_ = false;
  uint32_t sharedAt_ = 0, roleAt_ = 0;
  bool devDown_ = false;
  uint8_t devKey_ = 0;
  uint32_t devReleaseAt_ = 0;
  WakeupReason wake_ = WakeupReason::Other;
};

// The SiFli SF32LB57 EPD board (sf32lb57-epd-gyd7n6: KEY1 = power, KEY2 = up, KEY3 = down, FT5446 touch; no
// Confirm and no AI key). Default mapping (the user may change it). The backend posts
// KEY1/KEY2/KEY3 as BTN_POWER/BTN_UP/BTN_DOWN and touch as Touch events, and configures its frame with this:
//   Confirm      a touch tap (pages read wasTouchTap - nothing to configure); KEY1 short is Confirm only where
//                the power key's short press means nothing (shortPwrBtn != Sleep: the same shared-key rules
//                as ESP32 boards that wire Confirm and Power together), otherwise lock/wake as on ESP32
//   KEY1 long    the power key's long press (main.cpp power::pollKey: prompt at 1 s, off at 3 s)
//   KEY2 / KEY3  short: Up / Down (page turn, selection); KEY2 reports on release, because its hold is
//   KEY2 long    the voice capsule (user 11-22: NOT AI chat - that comes from the arc quick menu, in design):
//                BTN_CONFIRM held from 500 ms until release, which is what the ESP32 AI key's long press is
//                (ActivityManager's AI-key router: hold = capsule; it needs MappedInputManager::reservedAiKey()
//                to name BTN_CONFIRM on this board - SiFli BoardConfig). Nothing
//                on this board produces the router's tap (= pet).
inline EventFrame::Config boardKeyMapSifliGyd7n6(EventFrame::Config c) {
  c.sharedConfirmPowerKey = BTN_POWER;
  c.confirmPowerHoldMs = 400;
  c.longRoleKey = BTN_UP;
  c.longRole = BTN_CONFIRM;
  c.longRoleMs = 500;
  return c;
}

}  // namespace bobo::input
