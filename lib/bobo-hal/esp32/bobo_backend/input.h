// bobo-hal ESP32 backend for <bobo/input.h>. Included at the end of <bobo/input.h>; do not include directly.
//
// Frame layer: Device IS HalGPIO (lib/hal) and every function is the call on the global `::gpio` it stands
// for, always inlined - a converted call site compiles to exactly the call it replaced (the input codemod,
// scripts/bobo_input_codemod.py). InputManager (freeink-sdk) keeps sampling, debounce and touch
// classification unchanged (hot paths stay as they were); this header adds no object, no static RAM and no code to
// a firmware that does not call the event layer.
//
// Event layer: the ESP32 drivers are sampled, so there is no event queue. poll() is a Wake-only wait that
// the event-driven loop (BOBO_EVENT_LOOP=1) sleeps in: it returns Kind::Wake as soon as one of the board's
// input lines changes level - TCA9555 INT (volume keys; 4.7": also the power key and the SC7A20H INT1),
// BOOT/Confirm, the power GPIO, the touch INT pin, rawInputActive() (CST816S interrupt flag) - checked every
// kLineSliceMs (10 ms) with plain GPIO reads (no I2C of its own, no ISR added: InputManager / MetalioPlusBoard keep
// theirs), or false at the timeout. The pass that follows samples the keys through update() as always.
// Levels are compared with their value when poll() was entered, so a key held down does not keep waking it
// (nextSampleMs() paces the passes while something is held). With BOBO_EVENT_LOOP=0 poll() is a plain sleep
// and nextSampleMs() the fixed loop's 10 ms (nothing calls them then).
// No Key/Touch events, no KeyPolicy (setKeyPolicy() returns false): screens pick the press or release edge
// per call (wasPressed / wasReleased), which is the same immediate press-edge behaviour.
#pragma once

#include <HalGPIO.h>  // first: it brings Arduino.h, InputManager.h and BoardConfig.h in their usual order
#include <BoardConfig.h>
#if BOBO_EVENT_LOOP && (FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS)
#include <HalInputWait.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if BOBO_PM_LIGHT_SLEEP
#include <driver/gpio.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#endif

#include <type_traits>

namespace bobo::input {

using Device = ::HalGPIO;
using SourceFrame = ::InputManager::SourceFrame;
using WakeupReason = ::HalGPIO::WakeupReason;

// ---- frame layer: the HalGPIO call of the same name -----------------------------------------------------------
BOBO_INLINE Device& device() { return ::gpio; }
BOBO_INLINE void begin() { ::gpio.begin(); }
BOBO_INLINE void update() { ::gpio.update(); }
BOBO_INLINE bool isPressed(uint8_t key) { return ::gpio.isPressed(key); }
BOBO_INLINE bool wasPressed(uint8_t key) { return ::gpio.wasPressed(key); }
BOBO_INLINE bool wasReleased(uint8_t key) { return ::gpio.wasReleased(key); }
BOBO_INLINE bool wasAnyPressed() { return ::gpio.wasAnyPressed(); }
BOBO_INLINE bool wasAnyReleased() { return ::gpio.wasAnyReleased(); }
BOBO_INLINE unsigned long getHeldTime() { return ::gpio.getHeldTime(); }
BOBO_INLINE unsigned long getPowerButtonHeldTime() { return ::gpio.getPowerButtonHeldTime(); }
BOBO_INLINE bool rawInputActive() { return ::gpio.rawInputActive(); }
BOBO_INLINE bool hasTouch() { return ::gpio.hasTouch(); }
BOBO_INLINE bool hasHomeKey() { return ::gpio.hasHomeKey(); }
BOBO_INLINE bool hasEdgeSideButtons() { return ::gpio.hasEdgeSideButtons(); }
BOBO_INLINE bool wasTouchActivity() { return ::gpio.wasTouchActivity(); }
BOBO_INLINE unsigned long lastTouchHeldMs() { return ::gpio.lastTouchHeldMs(); }
BOBO_INLINE bool isUsbConnected() { return ::gpio.isUsbConnected(); }
BOBO_INLINE bool wasUsbStateChanged() { return ::gpio.wasUsbStateChanged(); }
BOBO_INLINE void setSharedConfirmPowerShortPressEmitsPower(bool enabled) {
  ::gpio.setSharedConfirmPowerShortPressEmitsPower(enabled);
}
BOBO_INLINE bool verifyPowerButtonWakeup() { return ::gpio.verifyPowerButtonWakeup(); }
BOBO_INLINE WakeupReason getWakeupReason() { return ::gpio.getWakeupReason(); }
#if !defined(BOBO_DEV_TOOLS) || BOBO_DEV_TOOLS
BOBO_INLINE void devPress(uint8_t key, uint32_t holdMs) { ::gpio.devPress(key, holdMs); }
#endif

// ---- board ----------------------------------------------------------------------------------------------------
BOBO_INLINE bool boardHasTouch() { return BoardConfig::hasTouch(); }
BOBO_INLINE bool boardHasHomeKey() { return BoardConfig::hasHomeKey(); }

BOBO_INLINE Caps caps() {
  Caps c;
  const auto& in = BoardConfig::ACTIVE.input;
  c.keys = static_cast<uint8_t>((in.back >= 0 ? 1u << BTN_BACK : 0u) | (in.confirm >= 0 ? 1u << BTN_CONFIRM : 0u) |
                                (in.left >= 0 ? 1u << BTN_LEFT : 0u) | (in.right >= 0 ? 1u << BTN_RIGHT : 0u) |
                                (in.up >= 0 ? 1u << BTN_UP : 0u) | (in.down >= 0 ? 1u << BTN_DOWN : 0u) |
                                (in.power >= 0 ? 1u << BTN_POWER : 0u));
  if (::InputManager::hasPhysicalButtonSources()) {
    c.keys |= static_cast<uint8_t>((1u << BTN_UP) | (1u << BTN_DOWN) | (1u << BTN_POWER));  // TCA9555 keys
  }
  c.touch = ::gpio.hasTouch();
  c.multiTouch = c.touch && BoardConfig::ACTIVE.touch.controller == BoardConfig::TouchController::Gt911;
  c.homeKey = ::gpio.hasHomeKey();
  c.edgeSideButtons = ::gpio.hasEdgeSideButtons();
  c.usbDetect = true;  // the usbDetect pin, else the battery sampler's charging state
  c.lid = false;
  c.events = false;
  c.aiKey = BoardConfig::isMetalioEInk4() || BoardConfig::isMetalioEInk4Plus();  // = MappedInputManager::reservedAiKey
  const auto& t = BoardConfig::ACTIVE.touch;
  c.touchWidth = static_cast<uint16_t>(t.rawMaxX - t.rawMinX + 1);
  c.touchHeight = static_cast<uint16_t>(t.rawMaxY - t.rawMinY + 1);
  return c;
}

// Deep sleep (HalPowerManager::startDeepSleep -> freeink::PowerManager::armPowerButtonWakeup): the power key
// only; the wake is a reset. No light-sleep wake is armed (esp_pm is off: BOBO_PM_LIGHT_SLEEP=0, the default).
BOBO_INLINE size_t wakeSources(WakeSource* out, size_t max) {
  if (!out || max == 0) return 0;
  WakeSource w;
  w.kind = Kind::Key;
  w.code = BTN_POWER;
  w.light = false;
  w.deep = true;
  out[0] = w;
  return 1;
}

// ---- event layer: Wake-only (see the top of this file) ----------------------------------------------------------
BOBO_INLINE bool setKeyPolicy(uint8_t, KeyPolicy) { return false; }
BOBO_INLINE KeyPolicy keyPolicy(uint8_t) { return KeyPolicy{}; }
BOBO_INLINE bool post(const Event&) { return false; }
BOBO_INLINE void dispatch(const Event&) {}

#if BOBO_EVENT_LOOP
// Line-check period of poll(). 10 ms = the fixed loop's idle slice, so an idle device wakes as often as before
// (test/event_loop_sim: 116 vs 115 task wake-ups/s) while every key line is now watched; 4 ms would take the
// median key latency from 13 to 10 ms at 268 wake-ups/s.
inline constexpr uint32_t kLineSliceMs = 10;

namespace detail {
// One bit per input line, 1 = asserted. Plain GPIO reads plus rawInputActive() (what the fixed loop's idle
// slices already call every 10 ms).
BOBO_INLINE uint32_t inputLines() {
  uint32_t m = 0;
  const auto& in = BoardConfig::ACTIVE.input;
  const int8_t keyPins[] = {in.back, in.confirm, in.left, in.right, in.up, in.down};
  for (uint32_t i = 0; i < 6; ++i) {
    if (keyPins[i] >= 0 && digitalRead(keyPins[i]) == LOW) m |= 1u << i;
  }
  if (in.power >= 0 && digitalRead(in.power) == (in.powerActiveHigh ? HIGH : LOW)) m |= 1u << 6;
#if FREEINK_DEVICE_METALIO_EINK4
  if (BoardConfig::isMetalioEInk4() && digitalRead(freeink::metalio::EXPANDER_INT_GPIO) == LOW) m |= 1u << 7;
#endif
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  if (BoardConfig::isMetalioEInk4Plus() && digitalRead(MPLUS_IOEXP_INT_GPIO) == LOW) m |= 1u << 7;
#endif
  const int8_t irq = BoardConfig::ACTIVE.touch.irq;
  if (BoardConfig::hasTouch() && irq >= 0 && digitalRead(irq) == LOW) m |= 1u << 8;
  if (::gpio.rawInputActive()) m |= 1u << 9;
  return m;
}
}  // namespace detail

BOBO_INLINE bool poll(Event& event, uint32_t waitMs) {
  if (waitMs == 0) return false;
  const uint32_t start = static_cast<uint32_t>(millis());
#if FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS
  const bool irq = halinputwait::supported();
#endif
  const uint32_t before = detail::inputLines();
  for (;;) {
    const uint32_t spent = static_cast<uint32_t>(millis()) - start;
    if (waitMs != kForever && spent >= waitMs) return false;
    const uint32_t left = waitMs == kForever ? kLineSliceMs : waitMs - spent;
    const uint32_t slice = left < kLineSliceMs ? left : kLineSliceMs;
#if FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS
    if (irq) {
      // Plus: all lines signal. S3: only the board-owned touch latch needs the
      // sampled fallback during this wait, not a pass through the firmware loop.
      if (halinputwait::wait(
#if FREEINK_DEVICE_METALIO_EINK4PLUS
              left
#else
              slice
#endif
              )) {
        event = Event{};
        event.kind = Kind::Wake;
        event.tMs = static_cast<uint32_t>(millis());
        return true;
      }
    } else
#endif
    {
      vTaskDelay(pdMS_TO_TICKS(slice) ?: 1);
    }
    const uint32_t changed = detail::inputLines() ^ before;
    if (changed) {
      event = Event{};
      event.tMs = static_cast<uint32_t>(millis());
      event.kind = Kind::Wake;
      event.code = static_cast<uint8_t>(__builtin_ctz(changed));
      return true;
    }
  }
}

// While a contact settles (InputManager's 5 ms debounce) or anything is held (long-press / power-key
// thresholds read getHeldTime()), the fixed loop's 10 ms cadence. So too while a line is asserted that no pass
// has turned into a key yet (it changed during the pass, after update() sampled it - poll() compares with the
// level at entry and would not see it; a line stuck asserted thus costs 10 ms passes, never a busy loop).
// Otherwise only a line change needs a pass.
BOBO_INLINE uint32_t nextSampleMs() {
  if (::gpio.buttonSources().pending) return 6;
  for (uint8_t k = 0; k <= BTN_POWER; ++k) {
    if (::gpio.isPressed(k)) return 10;
  }
  float nx = 0, ny = 0;
  if (::gpio.isTouchHeldAt(nx, ny)) return 10;
  if (detail::inputLines()) return 10;
  return kForever;
}
#else
BOBO_INLINE bool poll(Event&, uint32_t waitMs) {
  vTaskDelay(pdMS_TO_TICKS(waitMs));
  return false;
}
BOBO_INLINE uint32_t nextSampleMs() { return 10; }
#endif

#if BOBO_PM_LIGHT_SLEEP
// The default-off light-sleep switch (<bobo/input.h>). Not built by
// any shipped configuration and never run on a board. Turning it on needs CONFIG_PM_ENABLE=y and
// CONFIG_FREERTOS_USE_TICKLESS_IDLE=y in both boards' sdkconfig (neither is set today), and then the list
// in STEP5-INPUT.md section 5 (HalPowerManager::setPowerSaving() calls setCpuFrequencyMhz(), which fights
// esp_pm's frequency switching; USB-CDC logging stops in light sleep; level wake on a held key keeps the
// chip awake; the 4.7" TCA9555 INT is shared with the SC7A20H; Wi-Fi needs modem sleep; EPD rails).
#if !CONFIG_PM_ENABLE || !CONFIG_FREERTOS_USE_TICKLESS_IDLE
#error "BOBO_PM_LIGHT_SLEEP=1 needs CONFIG_PM_ENABLE=y and CONFIG_FREERTOS_USE_TICKLESS_IDLE=y (STEP5-INPUT.md section 5)"
#endif
// Level wake on the lines poll() watches (their asserted level), then esp_pm with light_sleep_enable: the idle
// task sleeps whenever no task is ready, and poll()'s vTaskDelay() is such a time.
BOBO_INLINE bool armLightSleep() {
  const auto& in = BoardConfig::ACTIVE.input;
  int8_t expanderInt = -1;
#if FREEINK_DEVICE_METALIO_EINK4
  if (BoardConfig::isMetalioEInk4()) expanderInt = freeink::metalio::EXPANDER_INT_GPIO;
#endif
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  if (BoardConfig::isMetalioEInk4Plus()) expanderInt = MPLUS_IOEXP_INT_GPIO;
#endif
  const int8_t touchInt = BoardConfig::hasTouch() ? BoardConfig::ACTIVE.touch.irq : static_cast<int8_t>(-1);
  const int8_t lowPins[] = {in.back, in.confirm, in.left, in.right, in.up, in.down, expanderInt, touchInt};
  for (const int8_t pin : lowPins) {
    if (pin >= 0 && gpio_wakeup_enable(static_cast<gpio_num_t>(pin), GPIO_INTR_LOW_LEVEL) != ESP_OK) return false;
  }
  if (in.power >= 0 &&
      gpio_wakeup_enable(static_cast<gpio_num_t>(in.power), in.powerActiveHigh ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL) !=
          ESP_OK) {
    return false;
  }
  if (esp_sleep_enable_gpio_wakeup() != ESP_OK) return false;
  esp_pm_config_t pm = {};
  pm.max_freq_mhz = static_cast<int>(getCpuFrequencyMhz());
  pm.min_freq_mhz = static_cast<int>(getXtalFrequencyMhz());
  pm.light_sleep_enable = true;
  return esp_pm_configure(&pm) == ESP_OK;
}
#endif

}  // namespace bobo::input

// Compile-time proof that the key codes and types are HalGPIO's / InputManager's own (no code or data).
static_assert(bobo::input::BTN_BACK == HalGPIO::BTN_BACK && bobo::input::BTN_CONFIRM == HalGPIO::BTN_CONFIRM &&
                  bobo::input::BTN_LEFT == HalGPIO::BTN_LEFT && bobo::input::BTN_RIGHT == HalGPIO::BTN_RIGHT &&
                  bobo::input::BTN_UP == HalGPIO::BTN_UP && bobo::input::BTN_DOWN == HalGPIO::BTN_DOWN &&
                  bobo::input::BTN_POWER == HalGPIO::BTN_POWER,
              "bobo::input key codes are HalGPIO's");
static_assert(bobo::input::BTN_POWER == InputManager::BTN_POWER && bobo::input::BTN_UP == InputManager::BTN_UP,
              "bobo::input key codes are InputManager's");
static_assert(std::is_same_v<bobo::input::Device, HalGPIO>, "Device is HalGPIO");
