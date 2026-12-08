#pragma once

#include <Arduino.h>
#include <InputManager.h>

class HalGPIO {
#if CROSSPOINT_EMULATED == 0
  InputManager inputMgr;
#endif

  bool lastUsbConnected = false;
  bool usbStateChanged = false;
  bool wakeLineHeldLow_ = false;  // verifyPowerButtonWakeup() on the Plus
  uint8_t previousCapacitivePageButtons = 0;
  bool capacitivePagePressed = false;
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  uint8_t devDown = 0, devPrev = 0, devPressedEdges = 0, devReleasedEdges = 0;
  unsigned long devReleaseAt = 0, devPressedAt = 0, devHeldMs = 0;
#endif

 public:
  HalGPIO() = default;

  // True when the board's page buttons sit on the left/right screen edges
  // rather than an off-screen vertical rocker. Drives side-hint placement and
  // the flipped large-step direction in selection activities.
  bool hasEdgeSideButtons() const;

  // Start button and touch input
  void begin();

  // Button input methods
  void update();
  bool isPressed(uint8_t buttonIndex) const;
  bool wasPressed(uint8_t buttonIndex) const;
  bool wasAnyPressed() const;
  bool wasReleased(uint8_t buttonIndex) const;
  bool wasAnyReleased() const;
  // Trusted Metalio scan, BTN_* indices. Other sources (cover glass and board
  // hook) are tracked separately even when they hold the same BTN_* bit.
#if CROSSPOINT_EMULATED
  InputManager::SourceFrame buttonSources() const { return {}; }  // no trusted physical origin
#else
  InputManager::SourceFrame buttonSources() const;
#endif
  unsigned long getHeldTime() const;
  unsigned long getPowerButtonHeldTime() const;
  // True when input is waiting, read straight from the hardware without going
  // through the debounced state: a button contact closed right now (ADC ladder
  // off its idle rail, or the power GPIO asserted) or a touch interrupt update()
  // has not read yet. Cheap enough to call every few ms.
  bool rawInputActive();
  bool hasTouch() const;
  // Capacitive Home key reported by the touch controller (X4 Pro). The tap
  // event fires on release and excludes a long hold.
  bool hasHomeKey() const;
  bool wasHomeKeyPressed() const;
  bool wasHomeKeyTapped() const;
  bool wasHomeKeyLongPressed() const;
  bool wasTouchTap(float& nx, float& ny) const;
  bool wasTouchDown(float& nx, float& ny) const;
  bool wasCapacitivePagePressed() const { return capacitivePagePressed; }
  bool isCapacitivePagePressed(uint8_t buttonIndex) const {
    return buttonIndex < 8 && (previousCapacitivePageButtons & (1u << buttonIndex)) != 0;
  }
  // Raw release edge, reported even when the contact was not a tap (swipe end,
  // drag-off). Snapshot builders forward it so interaction routing can clear
  // pressed state.
  bool wasTouchReleased() const;
  bool isTouchTapCandidate(float& nx, float& ny, unsigned long& heldMs) const;
  bool isTouchHeldAt(float& nx, float& ny) const;
  // One-shot long-press, fired by the SDK classifier while the finger is still
  // down (stationary contact held past its threshold). Position = touch-down
  // point. Callers that act on it should suppressTouchContact() so the lift
  // cannot also tap.
  bool wasTouchLongPress(float& nx, float& ny) const;
  // Ignore the remainder of the current contact (its continued hold and its
  // release edge). Self-clears once the contact ends.
  void suppressTouchContact();
  unsigned long lastTouchHeldMs() const;
  bool wasSwipe(float& nxStart, float& nyStart, float& nxEnd, float& nyEnd) const;
  bool wasTouchActivity() const;
  void setSharedConfirmPowerShortPressEmitsPower(bool enabled);

  // Verify that the physical power button remains held through input debounce.
  // Returns true if verification succeeded, false if device should return to sleep.
  // Should only be called when wakeup reason is PowerButton.
  // Metalio Plus (the key behind its expander): down when the board came up at the start of setup()
  // or over the next ~40 ms.
  bool verifyPowerButtonWakeup();
  // After a failed verifyPowerButtonWakeup() on the Plus: its wake line (GPIO2) was still low with the
  // key up and both expander ports read - held by something else, so the wake was no press.
  bool wakeLineHeldLow() const { return wakeLineHeldLow_; }

  // A deep-sleep wake whose sleep was armed only to try again (freeink::PowerManager::lastSleepArm():
  // the Plus's retry timer while its shared INT line was held low, or the release of a key still held
  // when sleep began), with the power key up: no press, the caller goes straight back to sleep. With
  // the key down it is a power-button wake instead.
  bool isRearmWake() const;

  // Check if USB is connected
  bool isUsbConnected() const;

  // Whether a cold boot with no USB detected can be trusted to mean a held
  // power button (button-energized rail with reliable USB detection). When
  // false, cold boots always proceed to a normal boot.
  bool coldBootImpliesPowerButton() const;

  // Returns true once per edge (plug or unplug) since the last update()
  bool wasUsbStateChanged() const;

  enum class WakeupReason { PowerButton, AfterFlash, AfterUSBPower, Other };

  WakeupReason getWakeupReason() const;

#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
  // Development builds only (serial CMD:AIKEY): close a raw button's contact for
  // holdMs as if a finger did. It enters below the button mapping, so the remap,
  // the system AI-key router and pages see exactly what a physical press gives
  // (no replay/injection flag). The first edge appears at the next update().
  void devPress(uint8_t buttonIndex, uint32_t holdMs);
#endif

  // Button indices
  static constexpr uint8_t BTN_BACK = 0;
  static constexpr uint8_t BTN_CONFIRM = 1;
  static constexpr uint8_t BTN_LEFT = 2;
  static constexpr uint8_t BTN_RIGHT = 3;
  static constexpr uint8_t BTN_UP = 4;
  static constexpr uint8_t BTN_DOWN = 5;
  static constexpr uint8_t BTN_POWER = 6;
};

extern HalGPIO gpio;
