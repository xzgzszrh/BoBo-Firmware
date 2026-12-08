#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

// 主页's 阅读目标 (UI.md 5.1): the daily goal's choices, the week's dots, the
// goal streaks and the gauge's "0:00". Pure (the day source is a callable), so
// the host tests run it; BoBoReadHome feeds it readingstats::daySeconds().
// Reading time is only counted while a BoBo account is signed in (D6).
namespace boboread::goal {

inline constexpr uint8_t kMinuteOptions[] = {5, 10, 15, 20, 30, 45, 60, 90, 120};
inline constexpr uint8_t kDefaultMinutes = 10;
inline constexpr uint8_t kYearOptions[] = {1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 24, 30, 50, 52, 100};
inline constexpr uint8_t kDefaultYear = 3;
// Days a streak is looked back over (readingstats keeps a 400-day ring).
inline constexpr int kStreakDays = 400;

template <size_t N>
int indexOf(const uint8_t (&options)[N], const uint8_t value) {
  for (size_t i = 0; i < N; ++i)
    if (options[i] == value) return static_cast<int>(i);
  return -1;
}

// The saved minutes, or the default when the value is none of the choices.
inline uint8_t minutesOf(const uint8_t saved) { return indexOf(kMinuteOptions, saved) >= 0 ? saved : kDefaultMinutes; }
inline uint8_t yearOf(const uint8_t saved) { return saved >= 1 && saved <= 100 ? saved : kDefaultYear; }

// C9: met = the goal was read that day; today, not met yet = open; a past day
// short of it = missed; the rest of the week = future (labels only).
enum class Dot : uint8_t { Future, Missed, Open, Met };

// Monday-first week of `today` (local day number; weekdayMon0 0 = Monday).
template <typename DaySeconds>
void week(const int32_t today, const int weekdayMon0, const uint32_t goalSeconds, DaySeconds&& seconds, Dot out[7]) {
  for (int i = 0; i < 7; ++i) {
    const int32_t day = today - weekdayMon0 + i;
    if (i > weekdayMon0) {
      out[i] = Dot::Future;
      continue;
    }
    const bool met = goalSeconds > 0 && seconds(day) >= goalSeconds;
    out[i] = met ? Dot::Met : i == weekdayMon0 ? Dot::Open : Dot::Missed;
  }
}

// Days in a row that met the goal: `current` ends today, or yesterday while
// today is still short of it; `best` is the longest run over kStreakDays
// (current included).
template <typename DaySeconds>
void streaks(const int32_t today, const uint32_t goalSeconds, DaySeconds&& seconds, int& current, int& best) {
  current = best = 0;
  if (goalSeconds == 0) return;
  int run = 0;
  bool open = true;  // still counting the run that reaches today / yesterday
  for (int k = 0; k < kStreakDays; ++k) {
    const bool met = seconds(today - k) >= goalSeconds;
    if (met) {
      ++run;
    } else {
      if (open && k > 0) {
        current = run;
        open = false;
      }
      if (k == 0) continue;  // today not met yet: the run may still end yesterday
      if (run > best) best = run;
      run = 0;
    }
  }
  if (open) current = run;
  if (run > best) best = run;
  if (current > best) best = current;
}

// "0:00", "1:05": hours and minutes read (the gauge's big numerals).
inline void clock(const uint32_t seconds, char* out, const size_t size) {
  const uint32_t minutes = seconds / 60;
  snprintf(out, size, "%u:%02u", static_cast<unsigned>(minutes / 60), static_cast<unsigned>(minutes % 60));
}

// The gauge's fill, per mille of the goal (capped).
inline int permille(const uint32_t seconds, const uint32_t goalSeconds) {
  if (goalSeconds == 0) return 0;
  const uint64_t p = static_cast<uint64_t>(seconds) * 1000 / goalSeconds;
  return p > 1000 ? 1000 : static_cast<int>(p);
}

}  // namespace boboread::goal
