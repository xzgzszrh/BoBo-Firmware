// bobo-hal ESP32 backend for <bobo/power.h>: a Constraint is the HalPowerManager::Lock it stands for. The
// always-inline constructor only constructs that member (one call to Lock::Lock()), the implicit destructor
// destroys it (one call to Lock::~Lock()), and the object has the Lock's size - so `bobo::power::Constraint c(...)`
// compiles to what `HalPowerManager::Lock c;` compiled to. Included at the end of <bobo/power.h>.
//
// The rest of the power interface (setCpuLevel, enterTier, armRtcWake, resetReason, battery) forwards to HalPowerManager,
// HalGPIO and ESP-IDF, always inlined; no caller on ESP32 yet (main.cpp keeps its own calls), so no code.
#pragma once

#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <esp_sleep.h>
#include <esp_system.h>

namespace bobo::power {

class Constraint {
 public:
  BOBO_INLINE explicit Constraint(const char* /*why*/, Tier /*deepestAllowed*/ = Tier::T0_Active) {}
  Constraint(const Constraint&) = delete;
  Constraint& operator=(const Constraint&) = delete;
  Constraint(Constraint&&) = delete;
  Constraint& operator=(Constraint&&) = delete;

 private:
  HalPowerManager::Lock lock_;
};

BOBO_INLINE uint8_t setCpuLevel(uint8_t level) {
  powerManager.setPowerSaving(level < 3);
  return level < 3 ? 0 : 3;
}

BOBO_INLINE bool enterTier(Tier t) {
  if (t == Tier::T2_Locked || t == Tier::T3_Off) {
    powerManager.startDeepSleep(::gpio, t == Tier::T3_Off ? HalPowerManager::Shutdown::Off
                                                          : HalPowerManager::Shutdown::Lock);
    return false;  // only when deep sleep did not start
  }
  return true;
}

BOBO_INLINE bool armRtcWake(uint32_t seconds) {
  if (!seconds) return esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER) == ESP_OK;
  return esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(seconds) * 1000000ULL) == ESP_OK;
}

BOBO_INLINE ResetReason resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_DEEPSLEEP:
      return ResetReason::Wake;
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return ResetReason::Watchdog;
    case ESP_RST_PANIC:
      return ResetReason::Panic;
    case ESP_RST_SW:
      return ResetReason::Software;
    case ESP_RST_BROWNOUT:
      return ResetReason::Brownout;
    default:
      return ResetReason::PowerOn;
  }
}

BOBO_INLINE Battery battery() {
  return Battery{powerManager.batteryMillivolts(), static_cast<int8_t>(powerManager.getBatteryPercentage()),
                 powerManager.isCharging(), ::gpio.isUsbConnected()};
}

}  // namespace bobo::power

static_assert(sizeof(bobo::power::Constraint) == sizeof(HalPowerManager::Lock), "Constraint is exactly the Lock");
