#pragma once

#include <BoardConfig.h>

#include <cstdint>

#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
#include <Arduino.h>
#include <HalTiltSensor.h>
#include <HapticManager.h>
#include <Logging.h>
#endif

// Application-owned feedback policy; the SDK owns motor timing and PWM.
class HalHaptics {
  // One duration-based profile for PWM and on/off motors. Full drive avoids
  // relying on PWM gain that an expander cannot provide; physical feel may differ.
  static constexpr uint32_t clickDuration(uint8_t level) { return level == 0 ? 12 : (level == 1 ? 16 : 22); }

#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
  static inline uint32_t s_lastFeedbackMs = 0;
  static inline bool s_hasFeedback = false;
  static bool throttled(uint32_t now) { return s_hasFeedback && uint32_t(now - s_lastFeedbackMs) < 60; }
  // A pulse started. The motor shakes the accelerometer, so tilt/shake page
  // turns ignore the pulse and its settling tail (a shake turned reader pages).
  static void accepted(uint32_t now, uint32_t durationMs) {
    s_lastFeedbackMs = now;
    s_hasFeedback = true;
    halTiltSensor.suppressFor(durationMs + 300);
  }
#endif

  static inline bool replay_ = false;

 public:
  static void reportDiagnostics() {
#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
    HapticManager::Diagnostics d;
    if (!HapticManager::getInstance().diagnostics(d)) return;
    LOG_INF(
        "HAP",
        "cutoff=%lu cutoff_late_us=%lu callback_late=%lu callback_max_us=%lu output_fail=%lu busy=%lu off_pending=%u",
        (unsigned long)d.cutoffs, (unsigned long)d.maxCutoffLateUs, (unsigned long)d.lateCallbacks,
        (unsigned long)d.maxCallbackLateUs, (unsigned long)d.outputFailures, (unsigned long)d.busyDrops,
        unsigned(d.offPending));
#endif
  }

  static void setReplay(bool replay) { replay_ = replay; }
  // Three long pulses: a timer ran out (番茄钟). Unlike key feedback it is no
  // reply to a touch, so the replay mute and the click throttle do not apply.
  static void alert(bool enabled) {
#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
    if (!enabled) return;
    auto& motor = HapticManager::getInstance();
    motor.setEnabled(true);
    if (!motor.begin()) return;
    motor.setIntensity(255);
    const HapticManager::Step pattern[] = {{90, 255}, {140, 0}, {90, 255}, {140, 0}, {90, 255}};
    if (motor.play(pattern, 5)) accepted(millis(), 550);
#else
    (void)enabled;
#endif
  }
  static void longPress(bool enabled, uint8_t intensity) {
#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
    if (!enabled || replay_) return;
    const uint32_t now = millis();
    if (throttled(now)) return;
    auto& motor = HapticManager::getInstance();
    motor.setEnabled(true);
    if (!motor.begin()) return;
    motor.setIntensity(255);
    const uint32_t d = clickDuration(intensity);
    const HapticManager::Step pattern[] = {{d, 255}, {35, 0}, {d, 255}};
    if (motor.play(pattern, 3)) accepted(now, 2 * d + 35);
#else
    (void)enabled;
    (void)intensity;
#endif
  }

  static void feedback(bool enabled, bool pressed, uint8_t intensity) {
#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
    if (!enabled || !pressed) return;
    if (replay_) {
      // Deferred input (a tap while a frame was drawing) replays without a click.
      LOG_DBG("HAP", "feedback muted: replayed input");
      return;
    }
    const uint32_t now = millis();
    if (throttled(now)) return;
    auto& motor = HapticManager::getInstance();
    motor.setEnabled(true);
    if (!motor.begin()) {
      LOG_DBG("HAP", "feedback dropped: motor begin failed");
      return;
    }
    motor.setIntensity(255);
    if (motor.pulse(clickDuration(intensity), 255)) {
      accepted(now, clickDuration(intensity));
    } else {
      LOG_DBG("HAP", "feedback dropped: pulse rejected");
    }
#else
    (void)enabled;
    (void)pressed;
    (void)intensity;
#endif
  }
};
