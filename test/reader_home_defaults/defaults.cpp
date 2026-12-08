// 2.5.5 defaults: the Today page opens on 最近阅读 (focus slot and lower module) on a new device or after a
// factory reset. Compiled against the real CrossPointSettings.h; run.py checks the load path and the
// removal of the reader toolbar setting.
#include <cassert>
#include <cstdio>

#include "CrossPointSettings.h"

int main() {
  // Never loaded: what a missing settings file leaves (new device / factory reset).
  const CrossPointSettings& fresh = CrossPointSettings::getInstance();
  assert(fresh.todayFocus == CrossPointSettings::TODAY_FOCUS_READING);
  assert(fresh.todayLower == CrossPointSettings::TODAY_LOWER_READING);
  // Persisted by value: the enum values the saved files carry must not move.
  static_assert(CrossPointSettings::TODAY_FOCUS_AUTO == 0 && CrossPointSettings::TODAY_FOCUS_READING == 1);
  static_assert(CrossPointSettings::TODAY_LOWER_SCHEDULE == 0 && CrossPointSettings::TODAY_LOWER_READING == 2);
  printf("PASS defaults/today-focus-and-lower-start-on-reading\n");
}
