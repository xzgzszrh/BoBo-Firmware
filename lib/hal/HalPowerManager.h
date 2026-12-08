#pragma once

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <InputManager.h>
#include <Logging.h>
#include <bobo/os.h>

#include <cassert>

#include "HalGPIO.h"

class HalPowerManager;
extern HalPowerManager powerManager;  // Singleton

class HalPowerManager {
  int normalFreq = 0;  // MHz
  bool isLowPower = false;
  uint8_t testWakeSeconds = 0;

  enum LockMode { None, NormalSpeed };
  LockMode currentLockMode = None;
  int fullSpeedHolds = 0;  // holdFullSpeed() count, under modeMutex
  bobo::os::MutexHandle modeMutex = nullptr;  // Protect access to currentLockMode

 public:
#if BOARD_HAS_PSRAM
  static constexpr int LOW_POWER_FREQ = 80;  // MHz
#else
  static constexpr int LOW_POWER_FREQ = 10;  // MHz
#endif
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;  // ms
  static constexpr unsigned long BATTERY_POLL_MS = 1000;       // ms

  // Also logs the reset reason, sets up the charger and takes the first
  // battery sample.
  void begin();

  // The battery sampler: about once a second (BATTERY_POLL_MS) one gauge read
  // feeds the level, the charging flag and the charger. The getters below
  // return its cached results, never an I2C read. Main loop only
  // (HalGPIO::update() calls it).
  void update();

  // Control CPU frequency for power saving
  void setPowerSaving(bool enabled);

  // Counted full-speed holds, from any task, for code that must not run at the idle clock and cannot
  // use Lock (one holder at a time). The SDMMC block device brackets every transfer with them on boards
  // whose idle clock is below 80 MHz: the S3 SDMMC host needs the 80 MHz APB, and at 10 MHz each command
  // times out (0x107). hold raises the clock at once; the idle loop lowers it once the count is zero.
  void holdFullSpeed();
  void releaseFullSpeed();

  // How a power-down started.
  enum class Shutdown : uint8_t { Lock = 1, Timeout = 2, Off = 3 };

  // Shutdown::Off pulses the power switch off (Metalio E-Ink 4 and 4 Plus). A lock, the
  // timeout, or a power-off the pulses did not cut: the peripherals asleep and
  // deep sleep until the power button (on the 4 Plus also until its standby window ends).
  // Should be called inside main loop() to handle the currentLockMode
  void startDeepSleep(HalGPIO& gpio, Shutdown kind = Shutdown::Lock);

  // Metalio E-Ink 4 Plus: the vendor's standby, 30 min before its power IC cuts the battery. Every deep
  // sleep runs in a window (RTC memory) and arms a timer for what is left of it. standbyWake(): this
  // boot is that timer's wake with no key down - Expired at the window's end, Early before it (sleep
  // again); None otherwise and on every other board. standbyPowerOff(): the power cut at the end (on USB
  // another window instead); returns only for a PWR:STANDBY test ending on USB, which boots on to report.
  // endStandby(): setup() went on into the UI.
  enum class StandbyWake : uint8_t { None, Early, Expired };
  StandbyWake standbyWake() const;
  void standbyPowerOff(HalGPIO& gpio);
  void endStandby();
  // Debug (PWR:STANDBY:<s>): the window, kept until a cold boot; 0 = the 30 min default. A window set
  // here that ends on USB wakes up once instead of sleeping on. PWR:STAT shows it and what is left of
  // the running one (-1: none).
  void setStandbySeconds(uint32_t seconds);
  uint32_t standbySeconds() const;
  int32_t standbyLeftSeconds() const;

  // Debug (PWR:KEY on USB): the deep sleep also wakes after `seconds` (any board).
  void setTestWake(uint8_t seconds) { testWakeSeconds = seconds; }

  // Deep-sleep wakes setup() sent straight back to sleep, counted in RTC memory since the last cold
  // boot (PWR:STAT): no verified power-key press (falseWakes; heldLow of them with the Plus's wake line
  // still held low after the expander read), and wakes armed only to re-arm (rearmWakes: the Plus's
  // held-low line retry, the release of a key held when sleep began).
  struct WakeStats {
    uint16_t falseWakes = 0;
    uint16_t heldLow = 0;
    uint16_t rearmWakes = 0;
  };
  void noteFalseWake(bool lineHeldLow);
  void noteRearmWake();
  WakeStats wakeStats() const;
  // What the sleep this boot woke from was armed for (freeink::PowerManager::lastSleepArm(): "key",
  // "int_retry", "release"); "-" when this boot was no deep-sleep wake.
  static const char* lastSleepArmName();

  // Battery level shown to the user (0-100).
  uint16_t getBatteryPercentage() const;
  // Charging as the status bar shows it: current into the cell, below 100 %.
  bool isCharging() const;
  // The last gauge sample: cell mV, Current() in mA (+ into the cell) and its
  // mean over the last minute.
  uint16_t batteryMillivolts() const;
  int16_t batteryCurrentMa() const;
  int16_t batteryAverageMa() const;
  // This boot's reset reason.
  static const char* resetReason();

  // RAII helper class to manage power saving locks
  // Usage: create an instance of Lock in a scope to disable power saving, for example when running a task that needs
  // full performance. When the Lock instance is destroyed (goes out of scope), power saving will be re-enabled.
  class Lock {
    friend class HalPowerManager;
    bool valid = false;

   public:
    explicit Lock();
    ~Lock();

    // Non-copyable and non-movable
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    Lock(Lock&&) = delete;
    Lock& operator=(Lock&&) = delete;
  };
};
