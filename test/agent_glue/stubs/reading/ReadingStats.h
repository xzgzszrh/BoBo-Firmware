#pragma once
#include <climits>
#include <cstdint>
#include <string>
namespace readingstats {
struct HabitWindow {
  std::string account;
  bool readable = false;
  bool clockValid = false;
  int32_t today = INT32_MIN;
  uint32_t todaySeconds = 0, weekSeconds = 0;
  int streak = 0;
  int32_t oldestDay = INT32_MIN;
  int activeDays = 0;
  uint32_t hours[24] = {};
  uint32_t windowSeconds = 0;
};
inline void habitWindow(HabitWindow& out, int = 7) { out = HabitWindow{}; }
inline int32_t today() { return INT32_MIN; }
}  // namespace readingstats
