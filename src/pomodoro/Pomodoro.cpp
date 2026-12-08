#include "Pomodoro.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <mutex>

#include "util/TimeUtils.h"
#include <bobo/time.h>
namespace pomodoro {
namespace {

constexpr const char* kPath = sdpaths::kPomodoroFile;
// A phase that ran out longer ago than this (the device slept through it) ends silently.
constexpr int32_t kLateMs = 60 * 1000;
constexpr uint32_t kMaxLateSeconds = 24 * 3600;
constexpr uint16_t kMaxToday = 999;

struct State {
  Phase phase = Phase::Idle;
  Phase timed = Phase::Focus;  // see Snapshot::timed
  uint32_t endMs = 0;          // running: millis() deadline
  uint32_t remaining = 0;      // paused: seconds left
  uint32_t length = 0;         // seconds of the timed phase
  uint8_t rounds = 0;
  uint16_t today = 0;
  uint32_t todayKey = 0;  // local yyyymmdd the count belongs to, 0 unknown
  Settings settings;
};

// All calls come from task context (loop and render tasks); the mutex keeps a
// snapshot from tearing while the loop task changes the state.
std::mutex mutex;
State state;
bool loaded = false;
std::atomic<uint32_t> gen{1};

bool runningPhase(const Phase p) { return p == Phase::Focus || p == Phase::ShortBreak || p == Phase::LongBreak; }

uint32_t dayKey(const uint32_t now) {
  std::tm t{};
  if (!now || !TimeUtils::getLocalDateTime(now, t)) return 0;
  return static_cast<uint32_t>((t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday);
}

uint32_t minutesOf(const Settings& s, const Phase p) {
  switch (p) {
    case Phase::ShortBreak:
      return s.shortMinutes;
    case Phase::LongBreak:
      return s.longMinutes;
    default:
      return s.focusMinutes;
  }
}

Settings clamped(Settings s) {
  s.focusMinutes = std::clamp(s.focusMinutes, kMinFocus, kMaxFocus);
  s.shortMinutes = std::clamp(s.shortMinutes, kMinShort, kMaxShort);
  s.longMinutes = std::clamp(s.longMinutes, kMinLong, kMaxLong);
  s.longEvery = std::clamp(s.longEvery, kMinEvery, kMaxEvery);
  return s;
}

uint32_t secondsLeft(const State& s) {
  if (runningPhase(s.phase)) {
    const auto left = static_cast<int32_t>(s.endMs - bobo::time::millis());
    return left > 0 ? static_cast<uint32_t>(left + 999) / 1000 : 0;
  }
  return s.phase == Phase::Paused ? s.remaining : s.length;
}

// Under the mutex. length: the phase's full seconds when resuming part of it.
void begin(State& s, const Phase p, const uint32_t seconds, const uint32_t length = 0) {
  s.phase = p;
  s.timed = p;
  s.length = length ? length : seconds;
  s.remaining = 0;
  s.endMs = bobo::time::millis() + seconds * 1000;
}

void idle(State& s, const Phase next) {
  s.phase = Phase::Idle;
  s.timed = next;
  s.length = minutesOf(s.settings, next) * 60;
  s.remaining = 0;
}

void save(const State& s) {
  JsonDocument doc;
  doc["v"] = 1;
  doc["phase"] = static_cast<uint8_t>(s.phase);
  doc["timed"] = static_cast<uint8_t>(s.timed);
  const uint32_t left = secondsLeft(s);
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  doc["end"] = runningPhase(s.phase) && now ? now + left : 0;
  doc["remain"] = left;
  doc["len"] = s.length;
  doc["rounds"] = s.rounds;
  doc["today"] = s.today;
  doc["day"] = s.todayKey;
  doc["focus"] = s.settings.focusMinutes;
  doc["short"] = s.settings.shortMinutes;
  doc["long"] = s.settings.longMinutes;
  doc["every"] = s.settings.longEvery;
  doc["auto"] = s.settings.autoStart ? 1 : 0;
  doc["haptic"] = s.settings.haptic ? 1 : 0;
  if (!PersistableStoreBase::writeDocToFile(kPath, doc)) LOG_ERR("POMO", "save failed");
}

// Under the mutex, once.
void load(State& s) {
  loaded = true;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(kPath, doc)) {
    idle(s, Phase::Focus);
    return;
  }
  Settings set;
  set.focusMinutes = doc["focus"] | set.focusMinutes;
  set.shortMinutes = doc["short"] | set.shortMinutes;
  set.longMinutes = doc["long"] | set.longMinutes;
  set.longEvery = doc["every"] | set.longEvery;
  set.autoStart = (doc["auto"] | 0) != 0;
  set.haptic = (doc["haptic"] | 1) != 0;
  s.settings = clamped(set);
  s.rounds = std::min<uint8_t>(doc["rounds"] | 0, s.settings.longEvery);
  s.today = std::min<uint16_t>(doc["today"] | 0, kMaxToday);
  s.todayKey = doc["day"] | 0u;

  const auto phase = static_cast<Phase>(std::min<uint8_t>(doc["phase"] | 0, static_cast<uint8_t>(Phase::Paused)));
  auto timed = static_cast<Phase>(std::min<uint8_t>(doc["timed"] | 1, static_cast<uint8_t>(Phase::LongBreak)));
  if (timed == Phase::Idle) timed = Phase::Focus;
  const uint32_t length = doc["len"] | 0;
  const uint32_t remain = doc["remain"] | 0;
  const uint32_t end = doc["end"] | 0;
  if (phase == Phase::Idle || !length) {
    idle(s, phase == Phase::Idle ? timed : Phase::Focus);
    return;
  }
  s.timed = timed;
  s.length = length;
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  if (runningPhase(phase) && end && now) {
    // Still counting down across the sleep; a deadline already passed is placed
    // that far in the past so tick() knows it is late.
    s.phase = timed;
    if (end > now) {
      s.endMs = bobo::time::millis() + (end - now) * 1000;
    } else {
      s.endMs = bobo::time::millis() - std::min(now - end, kMaxLateSeconds) * 1000;
    }
    return;
  }
  // Paused, or a running phase whose deadline the untrusted clock cannot place.
  s.phase = Phase::Paused;
  s.remaining = std::min(remain, length);
  if (!s.remaining) idle(s, timed);
}

State& ready() {
  if (!loaded) load(state);
  return state;
}

// Under the mutex: the phase that follows the timed one, cycle bookkeeping done.
Phase advance(State& s, const bool counted) {
  if (s.timed == Phase::Focus) {
    if (counted) {
      const uint32_t key = dayKey(TimeUtils::getCurrentValidTimestamp());
      if (key && key != s.todayKey) {
        s.today = 0;
        s.todayKey = key;
      }
      if (s.today < kMaxToday) ++s.today;
    }
    s.rounds = std::min<uint8_t>(s.rounds + 1, s.settings.longEvery);
    return s.rounds >= s.settings.longEvery ? Phase::LongBreak : Phase::ShortBreak;
  }
  if (s.timed == Phase::LongBreak) s.rounds = 0;
  return Phase::Focus;
}

void changed(const State& copy) {
  gen.fetch_add(1);
  save(copy);
}

}  // namespace

Snapshot snapshot() {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    copy = ready();
  }
  Snapshot out;
  out.phase = copy.phase;
  out.timed = copy.timed;
  out.remaining = secondsLeft(copy);
  out.length = copy.length;
  out.rounds = copy.rounds;
  out.roundsPerCycle = copy.settings.longEvery;
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  const uint32_t key = dayKey(now);
  out.today = key && copy.todayKey && key != copy.todayKey ? 0 : copy.today;
  out.endEpoch = out.running() && now ? now + out.remaining : 0;
  out.generation = gen.load();
  return out;
}

uint32_t generation() { return gen.load(); }

Phase phase() {
  std::lock_guard<std::mutex> lock(mutex);
  return ready().phase;
}

uint32_t remainingSeconds() {
  std::lock_guard<std::mutex> lock(mutex);
  return secondsLeft(ready());
}

Settings settings() {
  std::lock_guard<std::mutex> lock(mutex);
  return ready().settings;
}

void setSettings(const Settings& s) {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    st.settings = clamped(s);
    st.rounds = std::min(st.rounds, st.settings.longEvery);
    if (st.phase == Phase::Idle) idle(st, st.timed);
    copy = st;
  }
  changed(copy);
}

void start() {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    if (st.phase == Phase::Paused) {
      begin(st, st.timed, st.remaining, st.length);
    } else if (st.phase == Phase::Idle) {
      begin(st, st.timed, minutesOf(st.settings, st.timed) * 60);
    } else {
      return;
    }
    copy = st;
  }
  LOG_INF("POMO", "start phase=%u", static_cast<unsigned>(copy.phase));
  changed(copy);
}

void startTest(const uint32_t seconds) {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    begin(st, Phase::Focus, std::max<uint32_t>(1, seconds));
    copy = st;
  }
  changed(copy);
}

void pause() {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    if (!runningPhase(st.phase)) return;
    st.remaining = std::max<uint32_t>(1, secondsLeft(st));
    st.phase = Phase::Paused;
    copy = st;
  }
  changed(copy);
}

void resume() {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    if (st.phase != Phase::Paused) return;
    begin(st, st.timed, st.remaining, st.length);
    copy = st;
  }
  changed(copy);
}

void stop() {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    if (st.phase == Phase::Idle && st.timed == Phase::Focus && st.rounds == 0) return;
    st.rounds = 0;
    idle(st, Phase::Focus);
    copy = st;
  }
  LOG_INF("POMO", "stopped");
  changed(copy);
}

void skip() {
  State copy;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    if (st.phase == Phase::Idle && st.timed == Phase::Focus) return;
    const bool wasTiming = st.phase != Phase::Idle;
    const Phase next = advance(st, false);
    if (st.settings.autoStart && wasTiming)
      begin(st, next, minutesOf(st.settings, next) * 60);
    else
      idle(st, next);
    copy = st;
  }
  changed(copy);
}

Event tick(bool* late) {
  if (late) *late = false;
  State copy;
  Event event = Event::None;
  bool wasLate = false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    State& st = ready();
    if (!runningPhase(st.phase)) return Event::None;
    const auto over = static_cast<int32_t>(bobo::time::millis() - st.endMs);
    if (over < 0) return Event::None;
    wasLate = over > kLateMs;
    event = st.timed == Phase::Focus ? Event::FocusEnded : Event::BreakEnded;
    const Phase next = advance(st, true);
    if (st.settings.autoStart && !wasLate)
      begin(st, next, minutesOf(st.settings, next) * 60);
    else
      idle(st, next);
    copy = st;
  }
  LOG_INF("POMO", "%s ended%s, next=%u today=%u", event == Event::FocusEnded ? "focus" : "break",
          wasLate ? " (late)" : "", static_cast<unsigned>(copy.timed), static_cast<unsigned>(copy.today));
  changed(copy);
  if (late) *late = wasLate;
  return event;
}

bool preventsSleep() {
  std::lock_guard<std::mutex> lock(mutex);
  return loaded && runningPhase(state.phase);
}

}  // namespace pomodoro
