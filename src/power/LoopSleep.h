// The sleep part of the firmware's main loop, shared by every entry point (ESP32: src/main.cpp
// loop(), SiFli: its app entry). One pass, between the input update and the activity:
//   - the release of the press that woke / started the device is swallowed (it must not lock again, turn a page or
//     refresh);
//   - the screenshot chord (power + down) takes a screenshot, once per press, and swallows its keys;
//   - auto-sleep after SETTINGS' timeout without activity (not while a pomodoro phase runs);
//   - the power key (power/Power.h pollKey): released past the setting's threshold it locks, held 3 s it powers off;
//     only once it has been seen up since the start / wake and after allowSleepAt, and not with down held;
//   - the home key's frontlight toggle and refresh, the FORCE_REFRESH short press;
//   - a USB plug / unplug repaints the battery icon (not while reading).
// Returns false when the pass ends here (main.cpp's `return`), true to go on to the activity.
// enterSleep(fromTimeout, powerOff) is the platform's lock / power-off: ESP32 enterDeepSleep() (does not return;
// the wake is a reboot); a platform whose lock keeps RAM (ActivityManager::lockKeepingStack) returns after the wake,
// and the pass ends. toggleFrontlight() is the platform's frontlight toggle.
// Always inlined into the caller with the caller's state, so on ESP32 loop() compiles as it did with this code in it.
#pragma once

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <Logging.h>
#include <bobo/input.h>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "components/ButtonDevice.h"
#include "pomodoro/Pomodoro.h"
#include "power/Power.h"
#include "util/ScreenshotUtil.h"
#include <bobo/time.h>
namespace power {

// The loop state this part reads and writes; the entry point owns it.
struct LoopSleepState {
  unsigned long& lastActivityTime;  // the last user activity (millis)
  unsigned long& allowSleepAt;      // the power key acts from here on (2 s after the start / a wake)
  bool& wakePowerReleasePending;    // the release of the press that woke / started the device is still to come
};

template <class EnterSleep, class ToggleFrontlight>
inline __attribute__((always_inline)) bool serviceLoopSleep(const LoopSleepState& s, GfxRenderer& renderer,
                                                            MappedInputManager& mappedInputManager,
                                                            EnterSleep&& enterSleep,
                                                            ToggleFrontlight&& toggleFrontlight) {
  // Let wake continue as soon as its hold has been verified. The release of
  // that press, or of a power-on press still held when setup() ended, can
  // arrive after setup, so consume that one input frame rather than making it
  // a lock, a page turn, a refresh, or another power-button action.
  if (s.wakePowerReleasePending && !bobo::input::isPressed(bobo::input::BTN_POWER)) {
    s.wakePowerReleasePending = false;
    return false;
  }

  static bool screenshotButtonsReleased = true;
  static bool screenshotComboActive = false;
  static bool powerReleasedSinceWake = false;  // the power key below; cleared again by a wake (P7)
  if (bobo::input::isPressed(bobo::input::BTN_POWER) && bobo::input::isPressed(bobo::input::BTN_DOWN)) {
    screenshotComboActive = true;
    if (screenshotButtonsReleased) {
      screenshotButtonsReleased = false;
      {
        RenderLock lock;
        ScreenshotUtil::takeScreenshot(renderer);
      }
    }
    return false;
  }
  if (screenshotComboActive) {
    if (bobo::input::isPressed(bobo::input::BTN_POWER)) return false;
    screenshotButtonsReleased = true;
    screenshotComboActive = false;
    // Swallow the power release that ends the combo.
    if (bobo::input::wasReleased(bobo::input::BTN_POWER)) return false;
  }

  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
  // A running pomodoro phase holds auto-sleep off (the power key still sleeps);
  // the loop still drops to power saving meanwhile.
  if (sleepTimeoutMs > 0 && bobo::time::millis() - s.lastActivityTime >= sleepTimeoutMs && !pomodoro::preventsSleep()) {
    LOG_DBG("SLP", "Auto-sleep triggered after %lu ms of inactivity", sleepTimeoutMs);
    enterSleep(true, false);
    // ESP32: never reached (enterDeepSleep calls esp_deep_sleep_start); a RAM-keeping lock: back from the wake.
#if defined(BOBO_LOCK_KEEPS_RAM) && BOBO_LOCK_KEEPS_RAM
    powerReleasedSinceWake = false;  // As after a boot, the key must be seen up first
#endif
    return false;
  }

  // The power key acts only once it has been seen up since the start or the
  // last wake: a press still held from the wake or the power-on would
  // otherwise count towards the 3 s power-off hold once allowSleepAt expires.
  // ESP32's wake is a reboot (the static starts false again); a lock that keeps
  // RAM clears it when enterSleep() returns.
  if (!bobo::input::isPressed(bobo::input::BTN_POWER)) powerReleasedSinceWake = true;

  // Power key (power/Power.h): released past the setting's threshold it locks
  // (on release, so that a hold can be told apart); held 3 s it powers off,
  // prompting from 1 s. Not while the screenshot combination may be pressed.
  if (powerReleasedSinceWake && bobo::time::millis() >= s.allowSleepAt && !bobo::input::isPressed(bobo::input::BTN_DOWN)) {
    const power::KeyAction key = power::pollKey(renderer, SETTINGS.getPowerButtonDuration());
    if (key == power::KeyAction::Cancelled) return false;  // consume the release; no short-key action
    if (key == power::KeyAction::Click) {
      activityManager.openPetFromPowerKey();
      return false;
    }
    if (key != power::KeyAction::None) {
      enterSleep(false, key == power::KeyAction::Off);
      // ESP32: never reached (enterDeepSleep calls esp_deep_sleep_start); a RAM-keeping lock: back from the wake.
#if defined(BOBO_LOCK_KEEPS_RAM) && BOBO_LOCK_KEEPS_RAM
      powerReleasedSinceWake = false;  // The press that woke it is not a new press
#endif
      return false;
    }
  }

  // Refresh screen when power button is short-pressed with FORCE_REFRESH setting.
  if (mappedInputManager.homeButtonAction() == HomeButtonAction::ToggleFrontlight) {
    toggleFrontlight();
  }
  if (mappedInputManager.homeButtonAction() == HomeButtonAction::Refresh ||
      (!buttonui::kEnabled && SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
       mappedInputManager.wasReleased(MappedInputManager::Button::Power))) {
    LOG_DBG("MAIN", "Manual screen refresh triggered");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }

  // Refresh the battery icon when USB is plugged or unplugged.
  // Placed after sleep guards so we never queue a render that won't be processed.
  // Not while reading: there a repaint is a full page re-render (visible
  // flash, the AA pass re-running, and a frontlight dip under the refresh
  // load); the reader's status bar picks the charging state up on the next
  // page turn instead.
  if (bobo::input::wasUsbStateChanged() && !activityManager.isReaderActivity()) {
    activityManager.requestUpdate();
  }
  return true;
}

}  // namespace power
