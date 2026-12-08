// bobo-hal: power tiers and the constraints that hold the device in one.
//
//
//   Tier        T0_Active      rendering / interaction, full speed
//               T1_ReadingIdle between two page turns: RAM kept, wakes at once (ESP32: automatic light sleep,
//                              not enabled yet; SiFli: LIGHT/DEEP)
//               T2_Locked      lock screen (ESP32: deep sleep, wakes into a reboot)
//               T3_Off         long-term off with RTC wake
//   Constraint  RAII: while one exists, the device does not go below `deepestAllowed` (default T0_Active: also
//               keep full CPU speed). Not copyable or movable. `why` names the holder for the backend's diagnostics.
//               ESP32: exactly HalPowerManager::Lock (the PM lock that keeps the CPU at full frequency) - same size,
//               its constructor and destructor are the Lock's two calls; `why` and the tier generate no code.
//               SiFli: rt_pm_request / rt_pm_release of the matching sleep mode.
// The backend (<bobo_backend/power.h>) defines class Constraint with this constructor:
//   explicit Constraint(const char* why, Tier deepestAllowed = Tier::T0_Active);
//
// and these functions:
//   uint8_t setCpuLevel(uint8_t level)   0 = lowest ... 3 = highest. Returns the level in effect (a held T0
//                                        Constraint may keep full speed). ESP32: 3 = the normal clock, 0-2 =
//                                        HalPowerManager's power-saving clock (setPowerSaving); it returns the level
//                                        asked for, 3 or 0.
//   bool enterTier(Tier t)               T2 / T3 entered explicitly, after the caller prepared the device (screen,
//                                        radio, card: main.cpp enterDeepSleep()); T1 comes by itself when idle, T0
//                                        and T1 return true. A backend that keeps RAM in T2 returns once the lock is
//                                        armed (the caller then waits for the wake); ESP32: T2 and T3 are
//                                        HalPowerManager::startDeepSleep (Lock / Off) - deep sleep, the wake is a
//                                        reboot, so it does not return. False: refused (nothing changed).
//   bool armRtcWake(uint32_t seconds)    an RTC alarm `seconds` from now that wakes T2 / T3; 0 cancels it. ESP32:
//                                        the deep-sleep timer (esp_sleep_enable_timer_wakeup).
//   ResetReason resetReason()            why this boot started. ESP32: esp_reset_reason() (power-on, external and
//                                        USB resets -> PowerOn; deep-sleep wake -> Wake; the watchdogs -> Watchdog).
//   Battery battery()                    the last battery sample (never waits for the gauge/ADC). ESP32:
//                                        HalPowerManager's cached sample, usb = VBUS (HalGPIO).
#pragma once

#include <bobo/hal.h>

#include <cstdint>

namespace bobo::power {

enum class Tier : uint8_t { T0_Active, T1_ReadingIdle, T2_Locked, T3_Off };

enum class ResetReason : uint8_t { PowerOn, Wake, Watchdog, Panic, Software, Brownout };

struct Battery {
  uint16_t mv;    // cell voltage; 0 = no sample yet
  int8_t pct;     // 0..100; -1 = unknown
  bool charging;  // current into the cell
  bool usb;       // external power (VBUS) present
};

}  // namespace bobo::power

#include <bobo_backend/power.h>
