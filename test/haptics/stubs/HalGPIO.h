#pragma once
#include <Arduino.h>
#include <BoardConfig.h>
struct HalGPIO {
  enum : uint8_t { BTN_BACK, BTN_CONFIRM, BTN_LEFT, BTN_RIGHT, BTN_UP, BTN_DOWN, BTN_POWER };
  bool keys[7]{}, pressed[7]{}, released[7]{};
  bool touch = true, down = false, tap = false, longTouch = false, touchRelease = false;
  bool home = false, homeTap = false, homeLong = false, homePress = false, capPressed = false;
  float x = 100, y = 100;
  unsigned long held = 0;
  unsigned suppressed = 0;
  void update() {}
  struct SourceFrame {
    uint8_t physical, other, previousOther;
    bool supported, reliable, pending, systemTouch;
  };
  SourceFrame buttonSources() const { return {}; }  // board without source support
  bool hasTouch() const { return touch; }
  bool hasHomeKey() const { return home; }
  bool wasAnyPressed() const {
    for (bool p : pressed)
      if (p) return true;
    return false;
  }
  bool wasAnyReleased() const {
    for (bool p : released)
      if (p) return true;
    return false;
  }
  bool wasCapacitivePagePressed() const { return capPressed; }
  bool wasHomeKeyTapped() const { return homeTap; }
  bool wasHomeKeyLongPressed() const { return homeLong; }
  bool wasHomeKeyPressed() const { return homePress; }
  bool wasPressed(uint8_t b) const { return pressed[b]; }
  bool wasReleased(uint8_t b) const { return released[b]; }
  bool isPressed(uint8_t b) const { return keys[b]; }
  unsigned long getHeldTime() const { return held; }
  unsigned long getPowerButtonHeldTime() const { return held; }
  unsigned long lastTouchHeldMs() const { return held; }
  bool wasTouchDown(float& nx, float& ny) const {
    nx = x;
    ny = y;
    return down;
  }
  bool wasTouchTap(float& nx, float& ny) const {
    nx = x;
    ny = y;
    return tap;
  }
  bool wasTouchLongPress(float& nx, float& ny) const {
    nx = x;
    ny = y;
    return longTouch;
  }
  bool isTouchHeldAt(float& nx, float& ny) const {
    nx = x;
    ny = y;
    return down;
  }
  bool isTouchTapCandidate(float& nx, float& ny, unsigned long& ms) const {
    nx = x;
    ny = y;
    ms = held;
    return down;
  }
  bool wasTouchReleased() const { return touchRelease; }
  bool wasSwipe(float&, float&, float&, float&) const { return false; }
  void suppressTouchContact() {
    ++suppressed;
    down = tap = longTouch = touchRelease = false;
  }
};
