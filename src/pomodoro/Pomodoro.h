#pragma once

#include <cstdint>

// 番茄钟: one focus / break timer shared by the Pomodoro app, the Today page
// (its carousel page and lower panel) and the main loop (tick, alerts, the
// auto-sleep guard). State lives here, not in a screen, so it keeps running
// while the user reads or browses. Persisted to /.bobo/pomodoro.json on
// every state change (never per tick); a running phase is stored by its epoch
// end time when the clock is trusted, so it survives a manual sleep, else it
// comes back paused.
namespace pomodoro {

// Paused remembers the timed phase it interrupted (Snapshot::timed).
enum class Phase : uint8_t { Idle, Focus, ShortBreak, LongBreak, Paused };
enum class Event : uint8_t { None, FocusEnded, BreakEnded };

struct Settings {
  uint8_t focusMinutes = 25;
  uint8_t shortMinutes = 5;
  uint8_t longMinutes = 15;
  uint8_t longEvery = 4;  // focus rounds per cycle; the last is followed by a long break
  bool autoStart = false;  // start the next phase when one ends
  bool haptic = true;      // vibrate when a phase ends
};

// Setting ranges (the app's steppers clamp to them).
constexpr uint8_t kMinFocus = 1, kMaxFocus = 120;
constexpr uint8_t kMinShort = 1, kMaxShort = 30;
constexpr uint8_t kMinLong = 5, kMaxLong = 60;
constexpr uint8_t kMinEvery = 2, kMaxEvery = 8;

// A consistent copy for drawing (the render task reads it while the loop task
// ticks).
struct Snapshot {
  Phase phase = Phase::Idle;
  // Running / paused: the phase being timed. Idle: the phase start() begins.
  Phase timed = Phase::Focus;
  uint32_t remaining = 0;  // seconds left (the full length when idle)
  uint32_t length = 0;     // seconds of the timed phase
  uint32_t endEpoch = 0;   // when a running phase ends, 0 unknown / not running
  uint8_t rounds = 0;      // focus rounds done in this cycle
  uint8_t roundsPerCycle = 4;
  uint16_t today = 0;  // focus rounds completed today
  uint32_t generation = 0;

  bool running() const { return phase == Phase::Focus || phase == Phase::ShortBreak || phase == Phase::LongBreak; }
  bool paused() const { return phase == Phase::Paused; }
  bool active() const { return phase != Phase::Idle; }
  bool focus() const { return timed == Phase::Focus; }
  // Minutes shown for `remaining` (rounded up: 24:01 left reads 25).
  uint32_t remainingMinutes() const { return (remaining + 59) / 60; }
};

Snapshot snapshot();
// Bumps on every state change; screens redraw when it moves.
uint32_t generation();
// Shorthands for snapshot().phase / .remaining.
Phase phase();
uint32_t remainingSeconds();

Settings settings();
void setSettings(const Settings& s);

// Idle: starts the next phase (a focus round unless a break is due).
void start();
// Starts a focus round of `seconds` (serial test hook), whatever the state.
void startTest(uint32_t seconds);
void pause();
void resume();
// Ends the session: idle, the next start is a focus round.
void stop();
// Ends the current (or due) phase now without counting it and moves on.
void skip();

// Main loop, every pass: ends a phase whose time is up. late = it ended over a
// minute ago (the device was asleep), so there is nothing to alert about.
Event tick(bool* late = nullptr);

// A focus or break is counting down: the device must not auto-sleep.
bool preventsSleep();

}  // namespace pomodoro
