#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalHaptics.h>
#include <HapticManager.h>

#include <cassert>
#include <cstdio>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "components/HeaderBackTapTarget.h"

int main() {
  auto& motor = HapticManager::getInstance();
  HalGPIO gpio;
  GfxRenderer renderer;
  MappedInputManager input(gpio, renderer);
#if FREEINK_CAP_HAPTIC && !CROSSPOINT_EMULATED
  // First feedback at boot is valid; failed playback must not consume cooldown.
  motor.beginOk = false;
  haptic_feedback::touchAction();
  assert(motor.pulses == 0);
  motor.beginOk = true;
  motor.playOk = false;
  haptic_feedback::touchAction();
  assert(motor.pulses == 0);
  motor.playOk = true;
  haptic_feedback::touchAction();
  assert(motor.pulses == 1 && motor.steps[0].durationMs == 16);
  haptic_feedback::touchAction();
  haptic_feedback::touchAction(true);
  assert(motor.pulses == 1 && motor.patterns == 0);

  for (uint8_t level = 0; level < 3; ++level) {
    fakeNow += 100;
    SETTINGS.hapticIntensity = level;
    haptic_feedback::touchAction();
    const uint32_t duration = level == 0 ? 12 : level == 1 ? 16 : 22;
    assert(motor.master == 255 && motor.count == 1);
    assert(motor.steps[0].durationMs == duration && motor.steps[0].intensity == 255);
    fakeNow += 100;
    haptic_feedback::touchAction(true);
    assert(motor.count == 3 && motor.steps[0].durationMs == duration && motor.steps[2].durationMs == duration);
    assert(motor.steps[1].durationMs == 35 && motor.steps[1].intensity == 0);
    assert(motor.steps[0].intensity == 255 && motor.steps[2].intensity == 255);
  }

  fakeNow += 100;
  auto pulses = motor.pulses;
  auto patterns = motor.patterns;
  SETTINGS.vibration = CrossPointSettings::VIBRATION_OFF;
  haptic_feedback::touchAction();
  haptic_feedback::touchAction(true);
  assert(motor.pulses == pulses && motor.patterns == patterns);
  SETTINGS.vibration = 1;
  HalHaptics::feedback(true, false, 1);
  assert(motor.pulses == pulses);

  // A contact held beyond 60 ms still produces just the accepted action pulse.
  gpio.down = true;
  input.update();
  fakeNow += 180;
  input.update();
  assert(motor.pulses == pulses);
  gpio.down = false;
  gpio.tap = true;
  int x = 0, y = 0;
  assert(input.wasScreenTapped(x, y));
  assert(motor.pulses == pulses);  // sampling / blank-space tap is silent
  haptic_feedback::touchAction();
  assert(motor.pulses == ++pulses);
  gpio.tap = false;

  fakeNow += 800;
  gpio.longTouch = true;
  assert(input.wasScreenLongPress(x, y));
  assert(motor.patterns == patterns && gpio.suppressed == 1);
  haptic_feedback::touchAction(true);
  assert(motor.patterns == ++patterns);
  assert(!input.wasScreenLongPress(x, y));

  fakeNow += 800;
  HeaderBackTapTarget::set(0, 0, 50, 50);
  gpio.x = gpio.y = 10;
  gpio.longTouch = true;
  assert(input.wasHeaderBackLongPress());
  assert(motor.patterns == ++patterns);
  HeaderBackTapTarget::clear();

  // Header classification and buffering stay silent. Accepted Back is once per
  // frame, not once per 60 ms; neither physical Back nor replay gets another buzz.
  fakeNow += 100;
  HeaderBackTapTarget::set(0, 0, 50, 50);
  gpio.tap = true;
  input.update();
  assert(!input.wasScreenTapped(x, y));
  assert(input.wasBackGesture());
  assert(input.wasPressed(MappedInputManager::Button::Back, false));
  assert(input.wasReleased(MappedInputManager::Button::Back, false));
  assert(motor.pulses == pulses);
  assert(input.wasReleased(MappedInputManager::Button::Back));
  assert(motor.pulses == ++pulses);
  fakeNow += 120;
  assert(input.wasPressed(MappedInputManager::Button::Back));
  assert(input.wasReleased(MappedInputManager::Button::Back));
  assert(motor.pulses == pulses);
  gpio.tap = false;
  input.update();
  gpio.tap = true;
  input.update();
  assert(input.wasPressed(MappedInputManager::Button::Back));
  assert(motor.pulses == ++pulses);
  fakeNow += 100;
  MappedInputManager::beginReplay(0);
  MappedInputManager::injectButtonRelease(MappedInputManager::Button::Back);
  assert(input.wasReleased(MappedInputManager::Button::Back));
  assert(motor.pulses == pulses);
  MappedInputManager::endReplay();
  gpio.tap = false;
  gpio.released[HalGPIO::BTN_BACK] = true;
  input.update();
  assert(input.wasReleased(MappedInputManager::Button::Back));
  assert(motor.pulses == pulses);
  gpio.released[HalGPIO::BTN_BACK] = false;
  HeaderBackTapTarget::clear();

  // Physical presses and one-shot long presses remain; releases stay silent.
  fakeNow += 100;
  gpio.pressed[HalGPIO::BTN_CONFIRM] = gpio.keys[HalGPIO::BTN_CONFIRM] = true;
  input.update();
  assert(motor.pulses == ++pulses);
  gpio.pressed[HalGPIO::BTN_CONFIRM] = false;
  gpio.held = 800;
  fakeNow += 800;
  assert(input.wasLongPressed(MappedInputManager::Button::Confirm, 700));
  assert(!input.wasLongPressed(MappedInputManager::Button::Confirm, 700));
  assert(motor.patterns == ++patterns);
  gpio.keys[HalGPIO::BTN_CONFIRM] = false;
  gpio.released[HalGPIO::BTN_CONFIRM] = true;
  input.update();
  assert(motor.pulses == pulses && motor.patterns == patterns);
  gpio.released[HalGPIO::BTN_CONFIRM] = false;

  fakeNow += 100;
  gpio.capPressed = true;
  input.update();
  assert(motor.pulses == ++pulses);
  gpio.capPressed = false;
  fakeNow += 100;
  gpio.home = gpio.homeTap = true;
  input.update(true);
  assert(motor.pulses == ++pulses);
  gpio.homeTap = false;
  fakeNow += 100;
  input.update();  // deferred delivery does not buzz a second time
  assert(motor.pulses == pulses);
  fakeNow += 800;
  gpio.homeLong = true;
  input.update();
  assert(motor.patterns == ++patterns);
  gpio.homeLong = false;

  // All injection and action paths obey replay mute; it does not spend cooldown.
  fakeNow += 100;
  MappedInputManager::beginReplay(800, true);
  MappedInputManager::injectButtonPress(MappedInputManager::Button::Confirm);
  MappedInputManager::injectLongTap(100, 100);
  assert(input.wasScreenLongPress(x, y));
  haptic_feedback::touchAction();
  haptic_feedback::touchAction(true);
  assert(motor.pulses == pulses && motor.patterns == patterns);
  MappedInputManager::endReplay();
  haptic_feedback::touchAction();
  assert(motor.pulses == ++pulses);

  // millis rollover uses explicit 32-bit subtraction, also on 64-bit hosts.
  fakeNow = UINT32_MAX - 20;
  haptic_feedback::touchAction();
  assert(motor.pulses == ++pulses);
  fakeNow = 10;
  haptic_feedback::touchAction();
  assert(motor.pulses == pulses);
  fakeNow = 50;
  haptic_feedback::touchAction();
  assert(motor.pulses == ++pulses);
  std::puts(
      "HAL + actual MappedInput: shared durations, accepted actions, keys, long press, replay and rollover passed");
#else
  gpio.down = true;
  gpio.pressed[HalGPIO::BTN_CONFIRM] = true;
  input.update();
  haptic_feedback::touchAction();
  haptic_feedback::touchAction(true);
  assert(motor.pulses == 0 && motor.patterns == 0);
  std::puts("HAL capability-off / emulator no-op passed");
#endif
}
