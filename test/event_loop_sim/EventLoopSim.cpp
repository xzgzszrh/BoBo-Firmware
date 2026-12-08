// Host simulation of the firmware loop before/after BOBO_EVENT_LOOP.
//
// Virtual time in ms (FreeRTOS runs at 1 kHz, so a ms is the scheduler's resolution). One trace of physical
// key contacts drives the loops below:
//   esp32 / OFF  today's src/main.cpp loop: update() at the start of a pass, then delay(10) - or, after
//                IDLE_POWER_SAVING_MS without input, five delay(10) slices that end early when
//                rawInputActive() (power key level / touch interrupt flag; NOT the BOOT key or the TCA9555
//                volume keys) is true. Keys go through InputManager's debounce (a change commits on the
//                first sample more than DEBOUNCE_DELAY = 5 ms after it was first seen) - copied below from
//                freeink-sdk InputManager::update().
//   esp32 / ON   the BOBO_EVENT_LOOP pass end of src/main.cpp: same update() and debounce, then poll() until
//                the nearest deadline (util/LoopDeadline.h, the real class), at most the cap - 10 ms, 50 ms
//                idle: the service period of the modules still ticked once per pass - and at most
//                bobo::input::nextSampleMs() (6 ms while a change settles, 10 ms while held or while a line is
//                asserted); the ESP32 backend's poll() wakes when an input line (BOOT, power GPIO, TCA9555 INT,
//                rawInputActive) differs from its level at entry, checked every kLineSliceMs = 10 ms
//                (variants: 4 ms, 2 ms).
//   sifli / OFF  the same fixed delays over an event-queue backend: update() drains the queue into the real
//                EventFrame (<bobo/input_frame.h>) at the start of each pass.
//   sifli / ON   poll() blocks on the queue (the real EventPump + KeyClassifier) and returns at the event.
//   "idle cap 1000" variants: what a 1 s idle cap would give once the polled modules report deadlines too
//                (NOT what the firmware does today - its idle cap stays 50 ms; printed for the power work).
// Measured: input -> Activity latency (contact closes -> the pass whose update() reports wasPressed, i.e. the
// pass in which ActivityManager::loop() sees it), the event layer's Short for immediate vs long-press-bound
// keys, the lateness of every timer, the longest gap between passes, and task wake-ups per second when idle.
// Timers: "converted" = src/main.cpp registers the due time as a deadline with ON (power-saving entry,
// auto-sleep, display park, the 10 s MEM line, the 250 ms caption poll); "polled" = checked inside a module
// tick that runs once per pass (the clock's minute in the Home activity, and two stand-ins for the module
// timers - battery / playback / Wi-Fi linger at 1 s, the BoBo Cloud check-in at 30 s): with ON they run in the
// first pass after they fall due, as with OFF, so they may never be later than the fixed loop's pass gap.
// The pass itself costs kPassMs (no rendering: a render delays every variant equally).
#include <bobo/input.h>
#include <bobo/input_classify.h>
#include <bobo/input_frame.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <random>
#include <string>
#include <vector>

#include "util/LoopDeadline.h"

using bobo::input::Action;
using bobo::input::Event;
using bobo::input::Kind;

namespace {

constexpr uint32_t kPassMs = 2;
constexpr uint32_t kIdlePowerSavingMs = 3000;  // HalPowerManager::IDLE_POWER_SAVING_MS
constexpr uint32_t kSleepTimeoutMs = 60000;    // scaled down from SETTINGS (minutes) to fit many idle gaps
constexpr uint32_t kParkMs = 30000;            // idleDisplayWhileAwake() kIdleAfterMs
constexpr uint32_t kMemLogMs = 10000;          // LOG_LEVEL >= 2 heap line
constexpr uint32_t kCaptionPollMs = 250;       // SystemActivity caption poll
constexpr uint32_t kDebounceMs = 5;            // InputManager::DEBOUNCE_DELAY
constexpr uint32_t kSliceMs = 10;              // ESP32 backend poll() line check (kLineSliceMs)
constexpr uint32_t kForever = bobo::input::kForever;

enum Key : uint8_t { kConfirm = 1, kUp = 4, kDown = 5, kPower = 6 };
struct Contact {
  uint32_t t0, t1;  // closes, opens
  uint8_t key;
};

std::vector<Contact> makeTrace(uint32_t seed, uint32_t count) {
  std::mt19937 rng(seed);
  std::vector<Contact> out;
  uint32_t t = 1000;
  for (uint32_t i = 0; i < count; ++i) {
    // gaps: bursts of page turns (0.2-2 s), pauses past the power-saving threshold (3-20 s), and long idle
    // stretches past the auto-sleep / park timers (40-90 s)
    const uint32_t r = rng() % 100;
    const uint32_t gap = r < 60 ? 200 + rng() % 1800 : r < 92 ? 3000 + rng() % 17000 : 40000 + rng() % 50000;
    t += gap;
    const uint32_t k = rng() % 100;
    const uint8_t key = k < 55 ? (rng() % 2 ? kDown : kUp) : k < 85 ? kConfirm : kPower;
    const uint32_t held = 60 + rng() % 190;
    out.push_back({t, t + held, key});
    t += held;
  }
  return out;
}

constexpr int kTimerCount = 8;
struct TimerDef {
  const char* name;
  bool converted;
};
const TimerDef kTimers[kTimerCount] = {
    {"power-saving entry", true}, {"auto-sleep", true},           {"display park", true},
    {"MEM log 10 s", true},       {"caption poll 250 ms", true},  {"clock minute (polled)", false},
    {"module 1 s (polled)", false}, {"check-in 30 s (polled)", false},
};

struct Stats {
  std::vector<uint32_t> latency;       // contact -> pass reporting the press edge
  std::vector<uint32_t> shortLatency;  // contact -> event-layer Short (sifli)
  uint32_t missed = 0;
  uint32_t maxLate[kTimerCount] = {};
  uint32_t runs[kTimerCount] = {};
  uint32_t maxGapActive = 0, maxGapIdle = 0;
  uint64_t idleMs = 0, idleWakes = 0;
  uint64_t passes = 0;
};

uint32_t pct(std::vector<uint32_t> v, double p) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, static_cast<size_t>(p * (v.size() - 1) + 0.5))];
}

// ---- the loop's timers, as src/main.cpp and the modules check them (ON: the converted ones as deadlines) ----
struct Timers {
  uint32_t lastActivity = 0, lastInput = 0, lastMem = 0, lastCaption = 0, lastMinute = 0, last1s = 0, last30s = 0;
  bool saving = false, slept = false, parked = false;
  uint64_t epochBaseMs = 1795200000ull * 1000 + 17345;  // wall clock at t = 0 (not on a minute boundary)
  uint32_t due(int i) const {
    switch (i) {
      case 0: return saving ? kForever : lastActivity + kIdlePowerSavingMs;
      case 1: return slept ? kForever : lastActivity + kSleepTimeoutMs;
      case 2: return parked ? kForever : lastInput + kParkMs;
      case 3: return lastMem + kMemLogMs;
      case 4: return lastCaption + kCaptionPollMs;
      case 5: return static_cast<uint32_t>(((epochBaseMs + lastMinute) / 60000 + 1) * 60000 - epochBaseMs);
      case 6: return last1s + 1000;
      default: return last30s + 30000;
    }
  }
  void run(uint32_t now, Stats& s) {
    for (int i = 0; i < kTimerCount; ++i) {
      const uint32_t d = due(i);
      if (d == kForever || static_cast<int32_t>(now - d) < 0) continue;
      s.maxLate[i] = std::max(s.maxLate[i], now - d);
      ++s.runs[i];
      switch (i) {
        case 0: saving = true; break;
        case 1: slept = true; break;
        case 2: parked = true; break;
        case 3: lastMem = d; break;  // without drift, so lateness does not accumulate
        case 4: lastCaption = now; break;
        case 5: lastMinute = now; break;
        case 6: last1s = now; break;  // `if (millis() - last >= period) { last = millis(); ... }`
        default: last30s = now; break;
      }
    }
  }
  void input(uint32_t now) {
    lastActivity = lastInput = now;
    saving = slept = parked = false;
  }
  void deadlines(loopdeadline::Deadline& next) const {
    for (int i = 0; i < kTimerCount; ++i) {
      const uint32_t d = due(i);
      if (kTimers[i].converted && d != kForever) next.at(d);
    }
  }
};

// ---- ESP32: InputManager's sampled debounce ---------------------------------------------------------------
struct Esp32Input {
  const std::vector<Contact>& trace;
  uint8_t lastState = 0, currentState = 0;
  uint32_t lastDebounceTime = 0, lastExpanderRead = 0;
  explicit Esp32Input(const std::vector<Contact>& t) : trace(t) {}
  // index of the last contact that closed at or before `now` (the trace is sorted and non-overlapping)
  long last(uint32_t now) const {
    const auto it = std::upper_bound(trace.begin(), trace.end(), now,
                                     [](uint32_t t, const Contact& c) { return t < c.t0; });
    return static_cast<long>(it - trace.begin()) - 1;
  }
  uint8_t raw(uint32_t now) const {
    const long i = last(now);
    return i >= 0 && now < trace[i].t1 ? static_cast<uint8_t>(1u << trace[i].key) : 0;
  }
  // InputManager::update(): the press / release edges committed by this sample
  uint8_t released = 0;
  uint8_t update(uint32_t now) {
    const uint8_t state = raw(now);
    lastExpanderRead = now;
    uint8_t pressed = 0;
    released = 0;
    if (state != lastState) {
      lastDebounceTime = now;
      lastState = state;
    }
    if ((now - lastDebounceTime) > kDebounceMs && state != currentState) {
      pressed = state & ~currentState;
      released = currentState & ~state;
      currentState = state;
    }
    return pressed;
  }
  bool settling() const { return lastState != currentState; }
  bool held() const { return currentState != 0; }
  // rawInputActive(): power level (3.97 GPIO3; 4.7 via the expander read) - BOOT / volume keys are not seen
  bool rawInputActive(uint32_t now) const { return raw(now) & (1u << kPower); }
  // the ESP32 backend's input lines (ON): BOOT level, power level, TCA9555 INT (a volume / power change not
  // yet read)
  uint32_t lines(uint32_t now) const {
    const uint8_t r = raw(now);
    uint32_t m = (r & (1u << kConfirm) ? 1u : 0u) | (r & (1u << kPower) ? 2u : 0u);
    for (long i = last(now); i >= 0 && i > last(now) - 8; --i) {
      const Contact& c = trace[i];
      if (c.key == kConfirm) continue;
      if ((c.t0 > lastExpanderRead && c.t0 <= now) || (c.t1 > lastExpanderRead && c.t1 <= now)) m |= 4u;
    }
    return m;
  }
};

// ---- the loops -----------------------------------------------------------------------------------------------
enum class Loop { Off, On };

void notePass(Stats& s, const Timers& tm, uint32_t now, uint32_t lastPass) {
  const uint32_t gap = now - lastPass;
  const bool idleBefore = now - tm.lastActivity >= kIdlePowerSavingMs;
  uint32_t& g = idleBefore ? s.maxGapIdle : s.maxGapActive;
  if (s.passes) g = std::max(g, gap);
  ++s.passes;
}

Stats runEsp32(const std::vector<Contact>& trace, Loop mode, uint32_t idleCap, uint32_t sliceMs = kSliceMs) {
  Stats s;
  Esp32Input in(trace);
  Timers tm;
  size_t nextPress = 0;
  uint32_t now = 0, lastPass = 0;
  const uint32_t end = trace.back().t1 + 120000;
  while (now < end) {
    notePass(s, tm, now, lastPass);
    lastPass = now;
    const uint32_t passStart = now;
    const uint8_t pressed = in.update(now);
    if (pressed) {
      // the newest contact that closed by now is the one this edge reports; older unreported ones were lost
      long i = in.last(now);
      if (i >= static_cast<long>(nextPress) && (pressed & (1u << trace[i].key))) {
        s.latency.push_back(now - trace[i].t0);
        nextPress = static_cast<size_t>(i) + 1;
      }
    }
    if (pressed || in.released) tm.input(now);
    tm.run(now, s);
    now += kPassMs;
    const bool idle = now - tm.lastActivity >= kIdlePowerSavingMs;
    const uint32_t waitStart = now;
    uint32_t wakes = 0;
    if (mode == Loop::Off) {
      if (!idle) {
        now += 10;
        ++wakes;
      } else {
        for (int i = 0; i < 5; ++i) {
          now += 10;
          ++wakes;
          if (in.rawInputActive(now)) break;
        }
      }
    } else {
      // src/main.cpp BOBO_EVENT_LOOP pass end
      loopdeadline::Deadline next(passStart);
      tm.deadlines(next);
      uint32_t cap = idle ? idleCap : 10;
      // bobo::input::nextSampleMs(): settling -> 6, held or a line asserted that no pass has read -> 10
      const uint32_t sample = in.settling() ? kDebounceMs + 1 : (in.held() || in.lines(now)) ? 10 : kForever;
      cap = std::min(cap, sample);
      const uint32_t wait = next.waitMs(now, cap);
      // bobo::input::poll(): line check every sliceMs, back at a change against the level at entry
      const uint32_t before = in.lines(now);
      uint32_t spent = 0;
      while (spent < wait) {
        const uint32_t slice = std::min(sliceMs, wait - spent);
        now += slice;
        spent += slice;
        ++wakes;
        if (in.lines(now) != before) break;
      }
    }
    if (idle) {
      s.idleMs += now - waitStart + kPassMs;
      s.idleWakes += wakes + 1;
    }
  }
  s.missed = static_cast<uint32_t>(trace.size() - s.latency.size());
  return s;
}

Stats runSifli(const std::vector<Contact>& trace, Loop mode, uint32_t idleCap, bool longBound) {
  Stats s;
  bobo::input::EventFrame frame;
  bobo::input::EventPump pump;
  if (longBound) {
    for (uint8_t k : {kUp, kDown, kConfirm, kPower}) pump.keys.setPolicy(k, bobo::input::KeyPolicy{1000, 0});
  }
  // driver queue: Press at t0, Release at t1 (the button service's own latency is not modelled)
  std::deque<Event> q;
  for (const auto& c : trace) {
    for (int edge = 0; edge < 2; ++edge) {
      Event e;
      e.kind = Kind::Key;
      e.action = edge ? Action::Release : Action::Press;
      e.code = c.key;
      e.tMs = edge ? c.t1 : c.t0;
      q.push_back(e);
    }
  }
  std::sort(q.begin(), q.end(), [](const Event& a, const Event& b) { return a.tMs < b.tMs; });
  Timers tm;
  uint32_t now = 0, lastPass = 0;
  size_t nextPress = 0;
  const auto recv = [&](Event& e, uint32_t waitMs) {
    // blocks until the next queued event or the timeout (virtual time)
    const uint32_t until = waitMs == kForever ? 0xffffffffu : now + waitMs;
    if (!q.empty() && q.front().tMs <= until) {
      now = std::max(now, q.front().tMs);
      e = q.front();
      q.pop_front();
      return true;
    }
    now = until;
    return false;
  };
  const auto clock = [&] { return now; };
  const uint32_t end = trace.back().t1 + 120000;
  while (now < end) {
    notePass(s, tm, now, lastPass);
    lastPass = now;
    const uint32_t passStart = now;
    // update(): drain the queue (poll(e, 0)) into the frame, latch
    Event e;
    while (pump.poll(e, 0, recv, clock)) {
      if (e.action == Action::Short) s.shortLatency.push_back(now - (e.tMs - e.durationMs));
      frame.push(e);
    }
    frame.latch(now);
    if (frame.wasAnyPressed()) {
      while (nextPress < trace.size() && trace[nextPress].t0 <= now) {
        if (frame.wasPressed(trace[nextPress].key)) s.latency.push_back(now - trace[nextPress].t0);
        ++nextPress;
      }
      tm.input(now);
    }
    if (frame.wasAnyReleased()) tm.input(now);
    tm.run(now, s);
    now += kPassMs;
    const bool idle = now - tm.lastActivity >= kIdlePowerSavingMs;
    const uint32_t waitStart = now;
    uint32_t wakes = 0;
    if (mode == Loop::Off) {
      // the fixed loop; on SiFli there is no cheap "raw" check, so the idle slices run out
      now += idle ? 50 : 10;
      wakes += idle ? 5 : 1;
    } else {
      loopdeadline::Deadline next(passStart);
      tm.deadlines(next);
      uint32_t cap = idle ? idleCap : 10;
      cap = std::min(cap, frame.nextSampleMs());
      cap = std::min(cap, pump.nextDueMs(now));
      if (pump.poll(e, next.waitMs(now, cap), recv, clock)) {
        if (e.action == Action::Short) s.shortLatency.push_back(now - (e.tMs - e.durationMs));
        frame.push(e);
      }
      ++wakes;
    }
    if (idle) {
      s.idleMs += now - waitStart + kPassMs;
      s.idleWakes += wakes + 1;
    }
  }
  s.missed = static_cast<uint32_t>(trace.size() - s.latency.size());
  return s;
}

void print(const char* name, const Stats& s) {
  std::printf("%-30s latency median %3u p90 %3u p99 %3u max %3u ms (n=%zu, missed %u)", name, pct(s.latency, 0.5),
              pct(s.latency, 0.9), pct(s.latency, 0.99), pct(s.latency, 1.0), s.latency.size(), s.missed);
  if (!s.shortLatency.empty()) {
    std::printf(" | Short: median %u max %u ms", pct(s.shortLatency, 0.5), pct(s.shortLatency, 1.0));
  }
  std::printf("\n%-30s max pass gap active %u / idle %u ms; idle wake-ups %.0f/s\n", "", s.maxGapActive,
              s.maxGapIdle, s.idleMs ? 1000.0 * s.idleWakes / s.idleMs : 0.0);
  std::printf("%-30s timers late max (runs):", "");
  for (int i = 0; i < kTimerCount; ++i) std::printf("%s %s %u (%u)", i ? ";" : "", kTimers[i].name, s.maxLate[i], s.runs[i]);
  std::printf(" ms\n");
}

}  // namespace

int main(int argc, char** argv) {
  const uint32_t seed = argc > 1 ? static_cast<uint32_t>(std::stoul(argv[1])) : 5;
  const uint32_t count = argc > 2 ? static_cast<uint32_t>(std::stoul(argv[2])) : 3000;
  const auto trace = makeTrace(seed, count);
  std::printf("trace: %u contacts over %.1f min (seed %u), pass cost %u ms\n", count, trace.back().t1 / 60000.0, seed,
              kPassMs);
  const Stats eOff = runEsp32(trace, Loop::Off, 50), eOn = runEsp32(trace, Loop::On, 50);
  const Stats eOn4 = runEsp32(trace, Loop::On, 50, 4), eOn2 = runEsp32(trace, Loop::On, 50, 2);
  const Stats eOn1s = runEsp32(trace, Loop::On, 1000);
  const Stats sOff = runSifli(trace, Loop::Off, 50, false), sOn = runSifli(trace, Loop::On, 50, false);
  const Stats sOnLong = runSifli(trace, Loop::On, 50, true);
  const Stats sOn1s = runSifli(trace, Loop::On, 1000, false);
  print("esp32 OFF (today)", eOff);
  print("esp32 ON (firmware: 10/50 ms)", eOn);
  print("esp32 ON, line check 4 ms", eOn4);
  print("esp32 ON, line check 2 ms", eOn2);
  print("esp32 ON, idle cap 1000 *", eOn1s);
  print("sifli OFF (fixed delays)", sOff);
  print("sifli ON (10/50 ms)", sOn);
  print("sifli ON, long-press bound", sOnLong);
  print("sifli ON, idle cap 1000 *", sOn1s);
  std::printf("* not the step 5 firmware: needs the polled modules converted first (polled timers not checked)\n");
  int bad = 0;
  // A converted timer may be at most one pass cost late (it is checked in a pass that starts at its deadline,
  // or in the extra pass right after one it fell inside of); a polled one never later than the fixed loop's
  // longest pass gap. Run counts may differ by one per 100 because input lands in different passes and shifts
  // the activity-based timers; compared only when neither variant lost a press (with lost presses the fixed
  // loop sees fewer inputs, so its activity timers fire more often - auto-sleep while the user pressed keys).
  const auto timersOk = [&](const Stats& on, const Stats& off, const char* name, bool polledToo) {
    for (int i = 0; i < kTimerCount; ++i) {
      if (!kTimers[i].converted && !polledToo) continue;
      const uint32_t bound = kTimers[i].converted ? kPassMs : std::max(off.maxLate[i], std::max(off.maxGapActive, off.maxGapIdle));
      const uint32_t runsDiff = on.runs[i] > off.runs[i] ? 0 : off.runs[i] - on.runs[i];
      const bool sameInput = on.missed == 0 && off.missed == 0;
      if (on.maxLate[i] > bound || (sameInput && runsDiff > 1 + off.runs[i] / 100)) {
        std::printf("FAIL %s: timer %s late %u ms (bound %u), runs %u vs %u\n", name, kTimers[i].name, on.maxLate[i],
                    bound, on.runs[i], off.runs[i]);
        ++bad;
      }
    }
  };
  timersOk(eOn, eOff, "esp32", true);
  timersOk(eOn4, eOff, "esp32 4 ms", true);
  timersOk(sOn, sOff, "sifli", true);
  timersOk(sOnLong, sOff, "sifli long-bound", true);
  timersOk(eOn1s, eOff, "esp32 idle cap 1000", false);
  timersOk(sOn1s, sOff, "sifli idle cap 1000", false);
  // the acceptance checks of STEP5-INPUT.md: input -> Activity latency not higher than today, no press lost
  // that today's loop reports, no polled module waiting longer between passes
  const auto latencyOk = [&](const Stats& on, const Stats& off, const char* name) {
    if (pct(on.latency, 0.5) > pct(off.latency, 0.5) || pct(on.latency, 0.9) > pct(off.latency, 0.9) ||
        pct(on.latency, 1.0) > pct(off.latency, 1.0)) {
      std::printf("FAIL %s: ON latency higher than OFF\n", name);
      ++bad;
    }
    if (on.missed > off.missed) {
      std::printf("FAIL %s: %u presses never reported with ON (%u with OFF)\n", name, on.missed, off.missed);
      ++bad;
    }
    if (on.maxGapActive > off.maxGapActive || on.maxGapIdle > off.maxGapIdle) {
      std::printf("FAIL %s: a polled module would wait longer with ON (gap %u/%u vs %u/%u ms)\n", name,
                  on.maxGapActive, on.maxGapIdle, off.maxGapActive, off.maxGapIdle);
      ++bad;
    }
  };
  latencyOk(eOn, eOff, "esp32");
  latencyOk(eOn4, eOff, "esp32 4 ms");
  latencyOk(sOn, sOff, "sifli");
  // long-press-bound keys: the frame layer still reports the press edge at once; only the event-layer Short waits
  if (pct(sOnLong.latency, 1.0) > pct(sOn.latency, 1.0)) {
    std::printf("FAIL sifli long-bound: press edge delayed by the long-press policy\n");
    ++bad;
  }
  if (pct(sOn.shortLatency, 1.0) > 1) {
    std::printf("FAIL sifli: Short of a key without a long-press binding is not on the press edge\n");
    ++bad;
  }
  std::printf(bad ? "%d check(s) failed\n" : "all checks passed\n", bad);
  return bad ? 1 : 0;
}
