#include "HalStatusLed.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <driver/gpio.h>
#include <esp_timer.h>

#include <cstdint>

namespace statusled {
namespace {
constexpr uint32_t kPwmHz = 5000;  // the vendor's LED PWM
constexpr uint8_t kPwmBits = 8;
constexpr uint32_t kPwmMax = (1u << kPwmBits) - 1;
constexpr uint32_t kChargeDuty = 12;  // of 255 (about 5 %): a dim green while on USB power
// VBUS is an ADC2 sample on the Y1, and an ADC2 read can fail while Wi-Fi holds the ADC: the
// green goes off after this long without a USB sample, not on one bad read.
constexpr uint32_t kUsbGoneMs = 1500;
constexpr uint16_t kLowBatteryPercent = 10;
constexpr uint32_t kLowBlinkEveryMs = 10000;
constexpr uint64_t kLowBlinkUs = 60 * 1000;  // 60 ms lit every 10 s: tens of uA on average at most

enum Channel : uint8_t { Red = 0, Green = 1, Blue = 2 };

bool stopped = false;
bool greenOn = false;
bool pwmFailed = false;
bool usbSeen = false;
uint32_t lastUsbMs = 0;
uint32_t lastBlinkMs = 0;
esp_timer_handle_t blinkTimer = nullptr;

int8_t pinOf(const Channel c) { return BoardConfig::ACTIVE.leds.rgbPins[c]; }
uint32_t offLevel() { return BoardConfig::ACTIVE.leds.rgbActiveLow ? HIGH : LOW; }
uint32_t onLevel() { return BoardConfig::ACTIVE.leds.rgbActiveLow ? LOW : HIGH; }

// The pad on its plain GPIO output at the off level. The output latch is written first, so
// taking the pad back from LEDC does not flash the channel.
void park(const int8_t pin) {
  if (pin < 0) return;
  gpio_set_level(static_cast<gpio_num_t>(pin), offLevel());
  pinMode(pin, OUTPUT);
  digitalWrite(pin, offLevel());
}

void setGreen(const bool on) {
  const int8_t pin = pinOf(Green);
  if (pin < 0 || on == greenOn) return;
  if (on) {
    if (pwmFailed) return;
    if (!ledcAttach(pin, kPwmHz, kPwmBits)) {
      pwmFailed = true;  // no free LEDC channel: stay dark rather than retry every pass
      LOG_ERR("LED", "status LED: no PWM on GPIO%d", pin);
      park(pin);
      return;
    }
    // Active-low (common anode): the channel is lit while the pin is low, so invert the duty.
    ledcWrite(pin, BoardConfig::ACTIVE.leds.rgbActiveLow ? kPwmMax - kChargeDuty : kChargeDuty);
  } else {
    ledcDetach(pin);
    park(pin);
  }
  greenOn = on;
}

// esp_timer task: ends the red blink however long the main loop is busy.
void endBlink(void*) {
  const int8_t pin = pinOf(Red);
  if (pin >= 0) gpio_set_level(static_cast<gpio_num_t>(pin), offLevel());
}

void blinkRed(const uint32_t now) {
  const int8_t pin = pinOf(Red);
  if (pin < 0) return;
  lastBlinkMs = now;
  if (!blinkTimer) {
    esp_timer_create_args_t args = {};
    args.callback = &endBlink;
    args.name = "statusled";
    if (esp_timer_create(&args, &blinkTimer) != ESP_OK) {
      blinkTimer = nullptr;
      return;
    }
  }
  gpio_set_level(static_cast<gpio_num_t>(pin), onLevel());
  if (esp_timer_start_once(blinkTimer, kLowBlinkUs) != ESP_OK) endBlink(nullptr);
}
}  // namespace

void update(const bool usbPresent) {
  if (stopped || !BoardConfig::hasDiscreteRgbLed()) return;
  const uint32_t now = millis();
  if (usbPresent) {
    usbSeen = true;
    lastUsbMs = now;
  }
  const bool usb = usbSeen && now - lastUsbMs < kUsbGoneMs;
  setGreen(usb);
  if (usb || now - lastBlinkMs < kLowBlinkEveryMs) return;
  // A level of 0 % with no voltage yet is "not sampled", not an empty cell.
  if (powerManager.batteryMillivolts() > 0 && powerManager.getBatteryPercentage() < kLowBatteryPercent) blinkRed(now);
}

void stop() {
  if (stopped || !BoardConfig::hasDiscreteRgbLed()) return;
  stopped = true;
  if (blinkTimer) esp_timer_stop(blinkTimer);
  setGreen(false);
  park(pinOf(Red));
  park(pinOf(Blue));
}

}  // namespace statusled
