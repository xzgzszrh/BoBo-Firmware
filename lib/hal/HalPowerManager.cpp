#include "HalPowerManager.h"

#include <BoardConfig.h>
#include <Logging.h>
#include <PowerManager.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <bobo/kv.h>
#include <soc/soc_caps.h>

#include <algorithm>
#include <cassert>
#include <iterator>

#include "HalCharger.h"
#include "HalGPIO.h"
#include "HalStatusLed.h"
#include <bobo/os.h>

#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include <MetalioPlusBoard.h>
#include <esp_rtc_time.h>
#endif

HalPowerManager powerManager;  // Singleton instance

// The Wi-Fi CPU guard (net): src/NetworkStartup reports a join or a transfer in
// progress. Weak, so HAL-only builds link without it (and keep full speed with Wi-Fi).
namespace NetworkStartup {
bool busy() __attribute__((weak));
bool radioOn() __attribute__((weak));
}

// Both Metalio boards: a BQ27220 gauge (0x55) and a CX25601N charger (0x6B) on the
// board I2C bus, the gauge's own SOC register never configured for the cell (the
// Plus reads a flat 100 %). Each board shows the level its vendor firmware does.
#define BOBO_METALIO_GAUGE (FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS)

namespace {
constexpr int kWindow = 60;  // battery samples kept: one minute

#if FREEINK_DEVICE_METALIO_EINK4
// --- Battery ------------------------------------------------------------------
// Metalio E-Ink 4 ports the vendor's Bq27220Gauge::GetBatteryLevel()
// (reference/Metalio-E-INK4 main/boards/common/bq27220_gauge.cc): the gauge's
// SOC register was never configured for this cell, so the level is the cell
// voltage mapped linearly 3.30-4.28 V, averaged over 60 samples and moved at
// most 1 % per 30 s, up only while charging and down only otherwise. 100 %
// needs 4.28 V held for 30 s and lasts until 4.23 V. Charging means more than
// +5 mA into the cell, shown only below 100 %.
constexpr int kEmptyMv = 3300;
constexpr int kFullMv = 4280;  // full at rest; the charger's VREG is 4350 (HalCharger)
constexpr int kFullExitMv = 4230;
constexpr unsigned long kFullHoldMs = 30000;
constexpr unsigned long kStepMs = 30000;
constexpr int kDeadbandMa = 5;
// A cold boot reads the rested cell higher than the loaded one last shown:
// keep the saved level unless the rise is more than resting explains (then it
// was charged while off).
constexpr int kRestRisePct = 10;
#endif

#if FREEINK_DEVICE_METALIO_EINK4PLUS
// --- Battery (Metalio E-Ink 4 Plus) ---------------------------------------------
// The official firmware's Bq27220Gauge, ported as it is (reference/Metalio-E-INK4-Plus
// v2.0.77, main/boards/common/power/bq27220_gauge.{h,cc}; its board returns the
// sampler's cached level, metalio_e_ink4_plus_board.cc:134, sampled once a second by
// periph/metalio_sys_mon.cc:29). The Plus has no battery ADC or divider: Voltage()
// (0x08, mV) and Current() (0x0C, signed mA, + into the cell) of the BQ27220 at 0x55
// (config.h:87; read-pico-reader components/metalio_hw/metalio_charger.c:35-37 reads
// the same registers). Its SOC register is not configured for the cell, so:
//  - VoltageToPercent (cc:22): discharging, the 424860-2000 cell's 1 A discharge
//    curve (cc:17, 10 % points 3.30-4.21 V); charging, linear 3.30-4.30 V.
//  - FilterPush (cc:284): mean of the last 60 one-second samples; it starts over when
//    charging starts or stops (cc:178: the two curves are never mixed).
//  - Full (cc:196-216): 4.30 V held 30 s confirms 100 % until below 4.28 V; an
//    unconfirmed 100 % mean shows 95 %.
//  - ApplyMonoStep (cc:107): 5 % steps (floored), at most one per 30 s, up only while
//    charging or full, down only otherwise; a change of direction restarts the clock
//    (cc:221-229).
//  - No level for the first 3 s after boot (cc:143); charging = Current() > +5 mA and
//    level < 100 (cc:176, cc:230).
namespace plus {
constexpr int kFilterSize = 60;                         // bq27220_gauge.h:62
constexpr int kSocStepPct = 5;                          // h:63
constexpr int64_t kStartupDelayUs = 3LL * 1000 * 1000;  // h:64
constexpr int64_t kSamplePeriodUs = 1000LL * 1000;      // h:65
constexpr int64_t kSocStepUs = 30LL * 1000 * 1000;      // h:66
constexpr int64_t kFullHoldUs = 30LL * 1000 * 1000;     // h:67
constexpr uint16_t kFullConfirmMv = 4300;               // h:68
constexpr uint16_t kFullExitMv = 4280;                  // h:69
constexpr uint16_t kBatteryEmptyMv = 3300;              // cc:15
constexpr uint16_t kDischargeMv[] = {3300, 3481, 3565, 3624, 3663, 3702, 3757, 3828, 3919, 4021, 4211};  // cc:17

struct Gauge {
  float filterBuf[kFilterSize] = {};
  int filterIdx = 0;
  int filterCount = 0;
  float filterSum = 0.0f;
  bool filterPrimed = false;
  int displayed = -1;
  int64_t lastSampleUs = 0;
  int64_t lastFilterUs = 0;
  int64_t lastStepUs = 0;
  int64_t fullAboveSinceUs = 0;
  bool fullConfirmed = false;
  int lastChargeDir = 0;
};
Gauge gauge;

// Bq27220Gauge::VoltageToPercent (cc:22).
float voltageToPercent(const uint16_t mv, const bool charging) {
  if (mv <= kBatteryEmptyMv) return 0.0f;
  if (charging) {
    if (mv >= kFullConfirmMv) return 100.0f;
    return (mv - kBatteryEmptyMv) * 100.0f / (kFullConfirmMv - kBatteryEmptyMv);
  }
  for (int i = 1; i < 11; ++i) {
    if (mv <= kDischargeMv[i])
      return (i - 1) * 10.0f + (mv - kDischargeMv[i - 1]) * 10.0f / (kDischargeMv[i] - kDischargeMv[i - 1]);
  }
  return 100.0f;
}

// Bq27220Gauge::FilterPush (cc:284).
float filterPush(const float sample) {
  Gauge& g = gauge;
  if (!g.filterPrimed) {
    for (float& v : g.filterBuf) v = sample;
    g.filterSum = sample * kFilterSize;
    g.filterCount = kFilterSize;
    g.filterIdx = 0;
    g.filterPrimed = true;
    return sample;
  }
  g.filterSum -= g.filterBuf[g.filterIdx];
  g.filterBuf[g.filterIdx] = sample;
  g.filterSum += sample;
  g.filterIdx = (g.filterIdx + 1) % kFilterSize;
  if (g.filterCount < kFilterSize) g.filterCount++;
  return g.filterSum / g.filterCount;
}

// Bq27220Gauge::ApplyMonoStep (cc:107).
int applyMonoStep(int target, const bool charging, const int64_t now) {
  Gauge& g = gauge;
  target = std::clamp(target, 0, 100);
  target = (target / kSocStepPct) * kSocStepPct;
  if (g.displayed < 0) {
    g.displayed = target;
    g.lastStepUs = now;
    return g.displayed;
  }
  if (now - g.lastStepUs < kSocStepUs) return g.displayed;
  if (charging) {
    if (target > g.displayed) {
      g.displayed += kSocStepPct;
      g.lastStepUs = now;
    }
  } else if (target < g.displayed) {
    g.displayed -= kSocStepPct;
    g.lastStepUs = now;
  }
  return g.displayed;
}

// The rest of Bq27220Gauge::GetBatteryLevel (cc:171-231) on one good sample.
int sampleLevel(const uint16_t mv, const int16_t ma, const int64_t now, bool& charging) {
  Gauge& g = gauge;
  if (g.lastSampleUs != 0 && now - g.lastSampleUs > 2 * kSamplePeriodUs) g.fullAboveSinceUs = 0;
  g.lastSampleUs = now;
  const bool rawCharging = ma > 5;
  if (g.displayed >= 0 && rawCharging != (g.lastChargeDir > 0)) g.filterPrimed = false;
  float smoothed;
  if (!g.filterPrimed || now - g.lastFilterUs >= kSamplePeriodUs) {
    smoothed = filterPush(voltageToPercent(mv, rawCharging));
    g.lastFilterUs = now;
  } else {
    smoothed = g.filterSum / g.filterCount;
  }
  int target = std::clamp(static_cast<int>(smoothed), 0, 100);
  bool fullOk = false;
  if (mv >= kFullConfirmMv) {
    if (g.fullAboveSinceUs == 0) g.fullAboveSinceUs = now;
    fullOk = now - g.fullAboveSinceUs >= kFullHoldUs;
  } else {
    g.fullAboveSinceUs = 0;
  }
  if (fullOk) g.fullConfirmed = true;
  if (mv < kFullExitMv) g.fullConfirmed = false;
  if (target >= 100 && !g.fullConfirmed) target = 100 - kSocStepPct;
  if (g.fullConfirmed) target = 100;
  const bool discharging = ma < -5;
  const int dir = rawCharging ? 1 : (discharging ? -1 : 0);
  if (g.displayed >= 0 && dir != g.lastChargeDir) {
    g.lastStepUs = now;
    g.lastChargeDir = dir;
  } else if (g.displayed < 0) {
    g.lastChargeDir = dir;
  }
  const int level = applyMonoStep(target, rawCharging || g.fullConfirmed, now);
  charging = rawCharging && level < 100;
  return level;
}

// The gauge across a deep sleep. The vendor's standby is a light sleep: its Bq27220Gauge keeps the 60
// samples, the level shown and the step state. A lock here is a deep sleep, and the wake used to start
// over: one sample - 3 s after boot, under the wake's load - became the level, which could then not rise
// again before a charge (applyMonoStep). startDeepSleep() saves the state and begin() restores it after
// a deep sleep; a cold boot (the power IC off, a flash) starts over, as the vendor's does.
struct GaugeRtc {
  uint32_t magic;
  float filterBuf[kFilterSize];
  float filterSum;
  int32_t filterIdx;
  int32_t filterCount;
  int32_t displayed;
  int32_t lastChargeDir;
  uint8_t filterPrimed;
  uint8_t fullConfirmed;
};
constexpr uint32_t kGaugeRtcMagic = 0x47415532;  // "GAU2"
RTC_NOINIT_ATTR GaugeRtc gaugeRtc;

void saveGauge() {
  const Gauge& g = gauge;
  if (g.displayed < 0) {  // no level yet: the next boot samples afresh
    gaugeRtc.magic = 0;
    return;
  }
  std::copy(std::begin(g.filterBuf), std::end(g.filterBuf), gaugeRtc.filterBuf);
  gaugeRtc.filterSum = g.filterSum;
  gaugeRtc.filterIdx = g.filterIdx;
  gaugeRtc.filterCount = g.filterCount;
  gaugeRtc.displayed = g.displayed;
  gaugeRtc.lastChargeDir = g.lastChargeDir;
  gaugeRtc.filterPrimed = g.filterPrimed ? 1 : 0;
  gaugeRtc.fullConfirmed = g.fullConfirmed ? 1 : 0;
  gaugeRtc.magic = kGaugeRtcMagic;
}

bool restoreGauge() {
  const GaugeRtc& r = gaugeRtc;
  if (r.magic != kGaugeRtcMagic || r.displayed < 0 || r.displayed > 100 || r.filterIdx < 0 ||
      r.filterIdx >= kFilterSize || r.filterCount < 1 || r.filterCount > kFilterSize || r.lastChargeDir < -1 ||
      r.lastChargeDir > 1) {
    return false;
  }
  Gauge& g = gauge;
  std::copy(std::begin(r.filterBuf), std::end(r.filterBuf), g.filterBuf);
  g.filterSum = r.filterSum;
  g.filterIdx = r.filterIdx;
  g.filterCount = r.filterCount;
  g.displayed = r.displayed;
  g.lastChargeDir = r.lastChargeDir;
  g.filterPrimed = r.filterPrimed != 0;
  g.fullConfirmed = r.fullConfirmed != 0;
  // esp_timer starts over at every boot: no step for 30 s, the next sample goes into the mean.
  g.lastSampleUs = 0;
  g.lastFilterUs = 0;
  g.lastStepUs = 0;
  g.fullAboveSinceUs = 0;
  return true;
}
}  // namespace plus

// --- Standby power-off (Metalio E-Ink 4 Plus) --------------------------------------
// The vendor (reference/Metalio-E-INK4-Plus v2.0.77, main/boards/common/power_policy): 30 min in
// standby (power_policy_priv.h:50 standby_to_shutdown_sec), then PwrOffTask pulses the power IC
// off (power_hw.cc:383). A lock here is a deep sleep: it also arms a timer for what is left of the
// window, and the wake at its end cuts the power (HalPowerManager::standbyWake(), setup()). The
// deadline is RTC time (esp_rtc_get_time_us(), counting through deep sleep) kept in RTC memory, so
// the sleeps setup() sends straight back (a re-arm, a false wake) keep it; a boot on into the UI
// ends it (endStandby()).
namespace standby {
constexpr uint32_t kMagic = 0x53544259;  // "STBY"
constexpr uint32_t kDefaultSeconds = 30 * 60;
constexpr uint32_t kMinSeconds = 10;
constexpr uint32_t kMaxSeconds = 24 * 60 * 60;
constexpr uint64_t kSlackUs = 5ULL * 1000 * 1000;  // a timer wake this close to the end is the end
constexpr int kOffRounds = 3;                      // mplus_power_off() trains (3 s each) before deep sleep

struct Record {
  uint32_t magic;
  uint32_t seconds;     // the window; PWR:STANDBY sets it until a cold boot
  uint64_t deadlineUs;  // esp_rtc_get_time_us() at its end; 0 = no window running
  uint8_t testWake;     // this sleep was armed with a PWR:KEY test wake instead
  uint8_t test;         // set by PWR:STANDBY: a window ending on USB wakes up once (a test on the bench)
};
RTC_NOINIT_ATTR Record rec;

Record& get() {
  if (rec.magic != kMagic || rec.seconds < kMinSeconds || rec.seconds > kMaxSeconds) {
    rec = Record{kMagic, kDefaultSeconds, 0, 0, 0};
  }
  return rec;
}

uint64_t windowUs() { return static_cast<uint64_t>(get().seconds) * 1000000ULL; }

// Before a deep sleep: start a window unless one is running, then the timer for what is left of it.
void arm() {
  Record& r = get();
  const uint64_t now = esp_rtc_get_time_us();
  // A deadline further away than a whole window predates an RTC reset: start over.
  if (r.deadlineUs == 0 || r.deadlineUs > now + windowUs() + kSlackUs) r.deadlineUs = now + windowUs();
  uint64_t left = r.deadlineUs > now ? r.deadlineUs - now : 0;
  if (left < 1000000ULL) left = 1000000ULL;
  r.testWake = 0;
  esp_sleep_enable_timer_wakeup(left);
  LOG_INF("PWR", "standby: power off in %lu s", static_cast<unsigned long>(left / 1000000ULL));
}
}  // namespace standby
#endif

struct Battery {
  bool sampled = false;
  int16_t percent = -1;  // shown
  uint16_t mv = 0;
  int16_t ma = 0;
  bool charging = false;
  // Vendor FilterPush(): the linear level (0.01 %) over the last 60 samples,
  // and the current over the same window for its 1-minute mean.
  uint16_t level[kWindow] = {};
  uint32_t levelSum = 0;
  int16_t current[kWindow] = {};
  int32_t currentSum = 0;
  uint8_t idx = 0;
  uint8_t count = 0;
  unsigned long lastStepMs = 0;
  unsigned long fullSinceMs = 0;
  bool aboveFull = false;
  int8_t lastDir = 0;
  unsigned long lastPollMs = 0;
  int16_t saved = -1;  // the level shown before this boot
  bool savedFromRtc = false;
  int16_t savedNvs = -1;  // what NVS holds (rewritten only when it changes)
};
Battery battery;

// The shown level survives a restart or deep sleep here, a power-off in NVS.
constexpr uint32_t kRtcMagic = 0x42415431;  // "BAT1"
RTC_NOINIT_ATTR uint32_t rtcBatteryMagic;
RTC_NOINIT_ATTR int16_t rtcBatteryPercent;

constexpr char kNvs[] = "pwr";

// HalPowerManager::WakeStats across deep sleeps (and restarts); garbage on a cold boot until the magic is set.
constexpr uint32_t kWakeMagic = 0x57414b31;  // "WAK1"
RTC_NOINIT_ATTR uint32_t rtcWakeMagic;
RTC_NOINIT_ATTR uint16_t rtcFalseWakes;
RTC_NOINIT_ATTR uint16_t rtcHeldLowWakes;
RTC_NOINIT_ATTR uint16_t rtcRearmWakes;

void wakeStatsReady() {
  if (rtcWakeMagic == kWakeMagic) return;
  rtcFalseWakes = rtcHeldLowWakes = rtcRearmWakes = 0;
  rtcWakeMagic = kWakeMagic;
}

const char* sleepArmName(const freeink::PowerManager::SleepArm arm) {
  switch (arm) {
    case freeink::PowerManager::SleepArm::KeyPress:
      return "key";
    case freeink::PowerManager::SleepArm::IntRetry:
      return "int_retry";
    case freeink::PowerManager::SleepArm::KeyRelease:
      return "release";
    default:
      return "-";
  }
}

void setShown(const int percent) {
  battery.percent = static_cast<int16_t>(percent);
  rtcBatteryPercent = battery.percent;
  rtcBatteryMagic = kRtcMagic;
}

// The level shown now, for the next cold boot (on the Plus only what
// getBatteryPercentage() shows before the first sample).
void noteShutdown() {
  if (battery.percent < 0 || battery.percent == battery.savedNvs) return;
  bobo::storage::kv::Handle nvs;
  if (bobo::storage::kv::open(kNvs, bobo::storage::kv::ReadWrite, &nvs) != bobo::storage::kv::kOk) return;
  bobo::storage::kv::set_u8(nvs, "pct", static_cast<uint8_t>(battery.percent));
  battery.savedNvs = battery.percent;
  bobo::storage::kv::commit(nvs);
  bobo::storage::kv::close(nvs);
}

#if FREEINK_DEVICE_METALIO_EINK4PLUS
// The Plus: the sample PWR:STAT shows and the current's one-minute mean.
void noteSample(const uint16_t mv, const int16_t ma) {
  Battery& b = battery;
  b.currentSum += ma - b.current[b.idx];
  b.current[b.idx] = ma;
  b.idx = (b.idx + 1) % kWindow;
  if (b.count < kWindow) ++b.count;
  b.mv = mv;
  b.ma = ma;
  b.sampled = true;
}
#endif

#if FREEINK_DEVICE_METALIO_EINK4
// One sample through the vendor's FilterPush(), 100 % rules and ApplyMonoStep().
void applySample(const uint16_t mv, const int16_t ma, const unsigned long now) {
  Battery& b = battery;
  const int linear = mv >= kFullMv ? 10000 : mv <= kEmptyMv ? 0 : (mv - kEmptyMv) * 10000 / (kFullMv - kEmptyMv);
  if (!b.sampled) {
    for (auto& v : b.level) v = static_cast<uint16_t>(linear);  // the first sample fills the window
    b.levelSum = static_cast<uint32_t>(linear) * kWindow;
  } else {
    b.levelSum = b.levelSum - b.level[b.idx] + linear;
    b.level[b.idx] = static_cast<uint16_t>(linear);
  }
  b.currentSum += ma - b.current[b.idx];
  b.current[b.idx] = ma;
  b.idx = (b.idx + 1) % kWindow;
  if (b.count < kWindow) ++b.count;
  b.mv = mv;
  b.ma = ma;

  int target = static_cast<int>((b.levelSum / kWindow + 50) / 100);
  bool fullOk = false;
  if (mv >= kFullMv) {
    if (!b.aboveFull) b.fullSinceMs = now;
    b.aboveFull = true;
    fullOk = now - b.fullSinceMs >= kFullHoldMs;
  } else {
    b.aboveFull = false;
  }
  if (target >= 100 && !fullOk) target = 99;
  // At 100 % already: keep it until the hysteresis, not at every 4278/4280 wobble.
  if (b.sampled && b.percent >= 100 && mv >= kFullExitMv) target = 100;
  const bool charging = ma > kDeadbandMa;
  const bool discharging = ma < -kDeadbandMa;
  const int8_t dir = charging ? 1 : discharging ? -1 : 0;
  if (!b.sampled) {
    // The vendor anchors on the first sample; the level shown before this
    // boot wins after a restart, and after a rest unless it was charged.
    int shown = target;
    if (b.saved >= 0 && (b.savedFromRtc || (!charging && b.saved < target && target - b.saved <= kRestRisePct)))
      shown = b.saved;
    setShown(shown);
    b.lastStepMs = now;
    b.lastDir = dir;
    b.sampled = true;
  } else {
    // Plugged in or out: the 30 s step starts over (no instant +-1 %).
    if (dir != b.lastDir) {
      b.lastStepMs = now;
      b.lastDir = dir;
    }
    if (now - b.lastStepMs >= kStepMs && (charging ? target > b.percent : target < b.percent)) {
      setShown(b.percent + (charging ? 1 : -1));
      b.lastStepMs = now;
    }
  }
  if (fullOk && target >= 100 && b.percent == 99) setShown(100);
  b.charging = charging && b.percent < 100;
}
#endif
}  // namespace

void HalPowerManager::begin() {
  normalFreq = getCpuFrequencyMhz();
  modeMutex = bobo::os::mutex_create();
  assert(modeMutex != nullptr);

  if (rtcBatteryMagic == kRtcMagic && rtcBatteryPercent >= 0 && rtcBatteryPercent <= 100) {
    battery.saved = rtcBatteryPercent;
    // A restart keeps the level as it was; a deep sleep (hours, maybe charging
    // on USB) counts as a rest, like a power-off.
    battery.savedFromRtc = esp_reset_reason() != ESP_RST_DEEPSLEEP;
  }
  bobo::storage::kv::Handle nvs;
  if (bobo::storage::kv::open(kNvs, bobo::storage::kv::ReadWrite, &nvs) == bobo::storage::kv::kOk) {
    uint8_t pct = 0xFF;
    if (bobo::storage::kv::get_u8(nvs, "pct", &pct) == bobo::storage::kv::kOk && pct <= 100) battery.savedNvs = pct;
    bobo::storage::kv::close(nvs);
  }
  if (battery.saved < 0) battery.saved = battery.savedNvs;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  {
    const esp_reset_reason_t reset = esp_reset_reason();
    // A cold boot: no window survives it (nor a PWR:STANDBY setting).
    if (reset == ESP_RST_POWERON || reset == ESP_RST_BROWNOUT) standby::rec.magic = 0;
    if (reset == ESP_RST_DEEPSLEEP && plus::restoreGauge()) {
      setShown(plus::gauge.displayed);
      LOG_INF("PWR", "battery level kept across the sleep: %d%%", plus::gauge.displayed);
    }
  }
#endif
  charger::begin();
  update();  // the first sample
  wakeStatsReady();
  LOG_INF("PWR", "reset=%s wake=%d battery %umV %dmA %d%% (saved %d%s)", resetReason(),
          static_cast<int>(esp_sleep_get_wakeup_cause()), battery.mv, battery.ma, battery.percent, battery.saved,
          battery.savedFromRtc ? " rtc" : "");
  LOG_INF("PWR", "sleep armed=%s int_low_sleeps=%u false_wakes=%u held_low=%u rearm=%u", lastSleepArmName(),
          static_cast<unsigned>(freeink::PowerManager::sharedIntLowSleeps()), static_cast<unsigned>(rtcFalseWakes),
          static_cast<unsigned>(rtcHeldLowWakes), static_cast<unsigned>(rtcRearmWakes));
}

void HalPowerManager::noteFalseWake(const bool lineHeldLow) {
  wakeStatsReady();
  ++rtcFalseWakes;
  if (lineHeldLow) ++rtcHeldLowWakes;
}

void HalPowerManager::noteRearmWake() {
  wakeStatsReady();
  ++rtcRearmWakes;
}

HalPowerManager::WakeStats HalPowerManager::wakeStats() const {
  wakeStatsReady();
  WakeStats s;
  s.falseWakes = rtcFalseWakes;
  s.heldLow = rtcHeldLowWakes;
  s.rearmWakes = rtcRearmWakes;
  return s;
}

const char* HalPowerManager::lastSleepArmName() {
  return esp_reset_reason() == ESP_RST_DEEPSLEEP ? sleepArmName(freeink::PowerManager::lastSleepArm()) : "-";
}

HalPowerManager::StandbyWake HalPowerManager::standbyWake() const {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  if (esp_reset_reason() != ESP_RST_DEEPSLEEP || esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_TIMER) {
    return StandbyWake::None;
  }
  standby::Record& r = standby::get();
  if (r.deadlineUs == 0) return StandbyWake::None;
  if (r.testWake) {  // PWR:KEY's own wake: boots as it always did
    r.testWake = 0;
    return StandbyWake::None;
  }
  uint8_t keys = 0;
  if (mplus_boot_keys(&keys) && (keys & MPLUS_KEY_POWER)) return StandbyWake::None;  // a press: wake up
  if (esp_rtc_get_time_us() + standby::kSlackUs >= r.deadlineUs) return StandbyWake::Expired;
  // Before the end: the held-low line's retry (isRearmWake() sends it back), or the RC slow clock
  // ending the timer a little early - back to sleep for the rest, not up into the UI.
  return freeink::PowerManager::lastSleepArm() == freeink::PowerManager::SleepArm::IntRetry ? StandbyWake::None
                                                                                           : StandbyWake::Early;
#else
  return StandbyWake::None;
#endif
}

void HalPowerManager::standbyPowerOff(HalGPIO& gpio) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  charger::Status chg;
  // REG 0x1E VBUS_STAT: 0 no input, 7 OTG; anything else is an adapter or a host port.
  const bool usb = charger::read(chg) && chg.vbusStat != 0 && chg.vbusStat != 7;
  standby::Record& r = standby::get();
  r.deadlineUs = 0;
  if (usb && r.test) {
    // PWR:STANDBY on the bench: the end of the window was seen; up into the UI once to report it.
    r.test = 0;
    LOG_INF("PWR", "standby over on USB (vbus %u), PWR:STANDBY test: waking up", static_cast<unsigned>(chg.vbusStat));
    return;
  }
  if (usb) {
    // The pulses may not cut a USB-powered board, and a charging one may as well stay ready to wake:
    // another window, tried again at its end.
    LOG_INF("PWR", "standby over on USB (vbus %u): another window", static_cast<unsigned>(chg.vbusStat));
    startDeepSleep(gpio, Shutdown::Lock);
  }
  LOG_INF("PWR", "standby over: power off");
  startDeepSleep(gpio, Shutdown::Off);
#else
  startDeepSleep(gpio, Shutdown::Lock);
#endif
}

void HalPowerManager::endStandby() {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  standby::get().deadlineUs = 0;
#endif
}

void HalPowerManager::setStandbySeconds(const uint32_t seconds) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  standby::Record& r = standby::get();
  r.seconds = seconds == 0 ? standby::kDefaultSeconds
                           : std::clamp(seconds, standby::kMinSeconds, standby::kMaxSeconds);
  r.test = seconds != 0;
#else
  (void)seconds;
#endif
}

uint32_t HalPowerManager::standbySeconds() const {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  return standby::get().seconds;
#else
  return 0;
#endif
}

int32_t HalPowerManager::standbyLeftSeconds() const {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  const standby::Record& r = standby::get();
  if (r.deadlineUs == 0) return -1;
  const uint64_t now = esp_rtc_get_time_us();
  return r.deadlineUs > now ? static_cast<int32_t>((r.deadlineUs - now) / 1000000ULL) : 0;
#else
  return -1;
#endif
}

void HalPowerManager::update() {
  const unsigned long now = millis();
  if (!modeMutex || (battery.lastPollMs != 0 && now - battery.lastPollMs < BATTERY_POLL_MS)) return;
  battery.lastPollMs = now ? now : 1;
  static const BatteryMonitor monitor;
#if FREEINK_DEVICE_METALIO_EINK4
  uint16_t mv = 0;
  int16_t ma = 0;
  if (!monitor.readGaugeSample(mv, ma)) return;  // keep the last state; retried in a second
  applySample(mv, ma, now);
  charger::service(mv, ma);
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
  // Bq27220Gauge::GetBatteryLevel (cc:141): no level for the first 3 s after boot;
  // a failed read, or a voltage outside 2.5-5 V, is no sample (cc:160-170).
  const int64_t nowUs = esp_timer_get_time();
  if (nowUs < plus::kStartupDelayUs) {
    battery.lastPollMs = 0;  // sample again on the next pass
    return;
  }
  uint16_t mv = 0;
  int16_t ma = 0;
  if (!monitor.readGaugeSample(mv, ma) || mv < 2500 || mv > 5000) {
    plus::gauge.fullAboveSinceUs = 0;
    return;
  }
  bool charging = false;
  setShown(plus::sampleLevel(mv, ma, nowUs, charging));
  battery.charging = charging;
  noteSample(mv, ma);
  charger::service(mv, ma);
#else
  if (BoardConfig::ACTIVE.batteryAdc >= 0 && BoardConfig::ACTIVE.batteryGauge.gaugeAddr == 0) {
    // ADC battery path (e.g. JianShu Y1, E39P1): discard the first sample, take the median of 5,
    // record battery.mv, and apply notch hysteresis seeded from the RTC/NVS saved level.
    (void)monitor.readMillivolts();
    uint16_t samples[5];
    for (int i = 0; i < 5; ++i) samples[i] = monitor.readMillivolts();
    std::sort(samples, samples + 5);
    const uint16_t mv = samples[2];
    if (mv > 0) {
      battery.mv = mv;
      const uint16_t prev = battery.percent >= 0
                                ? static_cast<uint16_t>(battery.percent)
                                : (battery.saved >= 0 ? static_cast<uint16_t>(battery.saved) : 255u);
      setShown(BatteryMonitor::percentageFromMillivolts(mv, prev));
      battery.sampled = true;
    }
    // Boards without a dedicated CHRG/STDBY pin (JianShu Y1) use USB VBUS presence as the
    // charging indicator; boards with a STAT pin keep monitor.isCharging().
    battery.charging = BoardConfig::ACTIVE.batteryChargeStatus >= 0 ? monitor.isCharging() : gpio.isUsbConnected();
  } else {
    // Other boards show the gauge's own SOC and charge reading, sampled here.
    uint16_t percent = 0;
    if (monitor.readPercentageChecked(percent)) setShown(percent);
    battery.mv = monitor.readMillivolts();
    battery.charging = monitor.isCharging();
  }
#endif
}

void HalPowerManager::setPowerSaving(bool enabled) {
  if (normalFreq <= 0) {
    return;  // invalid state
  }

  // An idle association runs fine at 80 MHz (modem sleep between beacons); below that
  // the radio cannot run, and a join or a transfer in progress keeps full speed.
  // NetworkStartup's own state when linked: no Wi-Fi API call on every idle pass.
  const bool wifiOn = NetworkStartup::radioOn ? NetworkStartup::radioOn() : WiFi.getMode() != WIFI_MODE_NULL;
  if (wifiOn && (LOW_POWER_FREQ < 80 || !NetworkStartup::busy || NetworkStartup::busy())) {
    enabled = false;
  }

  // Held across the check and the switch: a Lock taken in between would find full speed, do
  // nothing, and then run at LOW_POWER_FREQ until the next key press.
  bobo::os::mutex_lock(modeMutex);
  const LockMode mode = currentLockMode;

  const bool held = fullSpeedHolds > 0;

  if (mode == None && !held && enabled && !isLowPower) {
    LOG_DBG("PWR", "Going to low-power mode");
    if (!setCpuFrequencyMhz(LOW_POWER_FREQ)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", LOW_POWER_FREQ);
      bobo::os::mutex_unlock(modeMutex);
      return;
    }
    isLowPower = true;

  } else if ((!enabled || mode != None || held) && isLowPower) {
    LOG_DBG("PWR", "Restoring normal CPU frequency");
    if (!setCpuFrequencyMhz(normalFreq)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", normalFreq);
      bobo::os::mutex_unlock(modeMutex);
      return;
    }
    isLowPower = false;
  }

  // Otherwise, no change needed
  bobo::os::mutex_unlock(modeMutex);
}

void HalPowerManager::startDeepSleep(HalGPIO& gpio, const Shutdown kind) {
  // The status LED's PWM and blink timer stop here; powerDownRailsForSleep() below then
  // holds its pins off through deep sleep (JianShu Y1; a no-op elsewhere).
  statusled::stop();
  // Hold every configured power-latch pin HIGH through deep sleep: deepSleep()
  // isolates all pads (esp_sleep_config_gpio_isolate), so a latch without an
  // armed hold loses its output driver and floats. holdPowerRails() asserted
  // the latches at boot but arms no sleep hold; arm it here instead.
  for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
    if (pin < 0) continue;
    const auto g = static_cast<gpio_num_t>(pin);
    // Release any surviving pad hold first: a held pad silently ignores the drive.
    gpio_hold_dis(g);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
    gpio_hold_en(g);
  }

  // Cut the gated peripheral rails (touch/SD/EPD on boards like the Sticky) and
  // hold the enables off through deep sleep — otherwise the GT911 and SD card
  // stay powered all through "off" and drain the battery. No-op on boards with
  // no switched rails (X4/X3). Trade-off: no touch-to-wake; wake is the power
  // button. Must run after display.deepSleep() so the panel controller gets its
  // deep-sleep command while its rail is still up (enterDeepSleep() in main.cpp
  // guarantees that ordering).
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  plus::saveGauge();
  if (kind == Shutdown::Off) {
    // The vendor's PwrOffTask (power_hw.cc:383-406): after the off screen, P1.3 pulse trains until the
    // power IC cuts the battery, the rails still up. The key up first, as on the 3.97 below: the IC
    // might not take the pulses while its key line is held, or power up again on the hold. Still
    // running after them: USB powers the board; deep sleep, and a new standby window below tries
    // again once it is unplugged.
    freeink::PowerManager::waitForPowerButtonRelease();
    noteShutdown();
    standby::get().deadlineUs = 0;
    for (int round = 0; round < standby::kOffRounds; ++round) {
      mplus_power_off();
      delay(200);
    }
    LOG_INF("PWR", "still powered after the off pulses (USB?): deep sleep");
  }
#endif

  freeink::PowerManager::powerDownRailsForSleep();

#if FREEINK_DEVICE_METALIO_EINK4
  // Only a power-off (long press) pulses the power switch, as the vendor's
  // PwrOffTask (power_hw.cc); the board is then off until the power key turns it
  // on (a cold boot), on USB too. A lock or the auto-sleep timeout deep-sleeps,
  // so a short press wakes it into the lock-screen resume: the vendor never
  // pulses on a short press, and in the USB test the switch ignored ten pulses
  // after a lock while one cut it after 已关机.
  if (kind == Shutdown::Off) {
    // The key is still down after the long press: the switch might not take
    // the pulses while its key line is held, or power up again on the hold.
    // Pulse once it is up (10 s at most; 已关机 is on the glass meanwhile).
    const int8_t key = BoardConfig::ACTIVE.input.power;
    const int down = BoardConfig::ACTIVE.input.powerActiveHigh ? HIGH : LOW;
    for (int i = 0; key >= 0 && i < 200 && digitalRead(key) == down; ++i) delay(50);
    noteShutdown();
    freeink::metalio::powerOff(10);
    LOG_INF("PWR", "still powered after the off pulses: deep sleep");
  }
#elif !FREEINK_DEVICE_METALIO_EINK4PLUS
  if (kind == Shutdown::Off && BoardConfig::ACTIVE.power.latch0 >= 0) {
    // Power-latch boards (e.g. JianShu Y1 GPIO3, E39P1 GPIO16): wait for the power key to be
    // released so dropping the latch cuts the rail cleanly; on USB, fall through to deep sleep.
    const int8_t key = BoardConfig::ACTIVE.input.power;
    const int down = BoardConfig::ACTIVE.input.powerActiveHigh ? HIGH : LOW;
    for (int i = 0; key >= 0 && i < 200 && digitalRead(key) == down; ++i) delay(50);
    noteShutdown();
    for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
      if (pin < 0) continue;
      const auto g = static_cast<gpio_num_t>(pin);
      gpio_hold_dis(g);
      pinMode(pin, OUTPUT);
      digitalWrite(pin, LOW);
    }
    delay(200);
    LOG_INF("PWR", "still powered after releasing latch: deep sleep");
  }
#endif
  // The level shown now, for the next cold boot (NVS "pwr"/"pct", written only on a change).
  noteShutdown();
#if FREEINK_DEVICE_METALIO_EINK4
  // Deep sleep keeps the screen/SD rail; touch, amplifier and audio module sleep.
  if (!freeink::metalio::sleepPeripherals()) LOG_INF("PWR", "touch did not take its sleep command");
#endif
  // PWR:KEY on USB (power::serialCommand): the deep sleep also ends by itself after
  // testWakeSeconds, on every board. This was armed on the 3.97" only, so a Plus
  // under test stayed asleep until a physical key press. Ordinary sleeps never set it.
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  // Every Plus sleep runs in a standby window; the wake at its end powers off (standbyWake()).
  standby::arm();
  if (testWakeSeconds) standby::get().testWake = 1;
#endif
  if (testWakeSeconds) esp_sleep_enable_timer_wakeup(testWakeSeconds * 1000000ULL);

#ifdef ENABLE_SERIAL_LOG
  // Tear down HWCDC so the host sees a clean disconnect and the peripheral
  // doesn't hold power domains that interfere with USB-powered GPIO wake.
  // logSerial is the raw HWCDC reference; Serial is the MySerialImpl proxy
  // (which doesn't expose end()).
  logSerial.end();
#endif

  // Waits for the power button to be physically released (so holding it doesn't
  // immediately wake the device again), then arms the wake source and sleeps.
  freeink::PowerManager::deepSleepUntilPowerButton();
}

uint16_t HalPowerManager::getBatteryPercentage() const {
  return battery.percent >= 0 ? battery.percent : (battery.saved >= 0 ? battery.saved : 0);
}

bool HalPowerManager::isCharging() const { return battery.charging; }

uint16_t HalPowerManager::batteryMillivolts() const { return battery.mv; }

int16_t HalPowerManager::batteryCurrentMa() const { return battery.ma; }

int16_t HalPowerManager::batteryAverageMa() const {
  return battery.count ? static_cast<int16_t>(battery.currentSum / battery.count) : 0;
}

const char* HalPowerManager::resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
      return "poweron";
    case ESP_RST_SW:
      return "sw";
    case ESP_RST_PANIC:
      return "panic";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
      return "wdt";
    case ESP_RST_DEEPSLEEP:
      return "deepsleep";
    case ESP_RST_BROWNOUT:
      return "brownout";
    case ESP_RST_USB:
      return "usb";
    default:
      return "other";
  }
}

void HalPowerManager::holdFullSpeed() {
  if (!modeMutex) return;  // before begin(): still at the boot clock
  bobo::os::mutex_lock(modeMutex);
  ++fullSpeedHolds;
  const bool raise = isLowPower;
  bobo::os::mutex_unlock(modeMutex);
  if (raise) setPowerSaving(false);
}

void HalPowerManager::releaseFullSpeed() {
  if (!modeMutex) return;
  bobo::os::mutex_lock(modeMutex);
  if (fullSpeedHolds > 0) --fullSpeedHolds;
  bobo::os::mutex_unlock(modeMutex);
}

HalPowerManager::Lock::Lock() {
  bobo::os::mutex_lock(powerManager.modeMutex);
  // Current limitation: only one lock at a time
  if (powerManager.currentLockMode != None) {
    LOG_ERR("PWR", "Lock already held, ignore");
    valid = false;
  } else {
    powerManager.currentLockMode = NormalSpeed;
    valid = true;
  }
  bobo::os::mutex_unlock(powerManager.modeMutex);
  if (valid) {
    // Immediately restore normal CPU frequency if currently in low-power mode
    powerManager.setPowerSaving(false);
  }
}

HalPowerManager::Lock::~Lock() {
  bobo::os::mutex_lock(powerManager.modeMutex);
  if (valid) {
    powerManager.currentLockMode = None;
  }
  bobo::os::mutex_unlock(powerManager.modeMutex);
}
