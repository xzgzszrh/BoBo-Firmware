// 黑色深度 five levels and the 2.5 migration (src/util/BlackDepthLevels.h).
// g++ -std=c++17 -I src test/black_depth/BlackDepthTest.cpp && ./a.out
#include <cassert>
#include <cstdio>

#include "util/BlackDepthLevels.h"

int main() {
  using namespace blackdepth;
  static_assert(kLevels == 5);
  for (int i = 0; i < kLevels; ++i) assert(kLevelMv[i] == 1200 + 100 * i);  // 1.2-1.6 V, 0.1 V steps
  // 2.5 presets -> nearest new level: 默认 1.2 -> 1.2, 中 1.6 -> 1.6, 强 2.0 -> 1.6.
  assert(fromLegacyIndex(0) == 0 && kLevelMv[fromLegacyIndex(0)] == 1200);
  assert(fromLegacyIndex(1) == 4 && kLevelMv[fromLegacyIndex(1)] == 1600);
  assert(fromLegacyIndex(2) == 4 && kLevelMv[fromLegacyIndex(2)] == 1600);
  assert(fromLegacyIndex(3) == 0 && fromLegacyIndex(255) == 0);  // out of range: 2.5's own default
  // Downgrade key: nearest old preset, ties toward the lower voltage.
  const unsigned expectLegacy[kLevels] = {0, 0, 0, 1, 1};  // 1.2 1.3 1.4(tie) 1.5 1.6
  for (unsigned i = 0; i < kLevels; ++i) assert(toLegacyIndex(i) == expectLegacy[i]);
  assert(toLegacyIndex(9) == 0);
  // Round trip of the 2.5 values that exist in 2.6 is exact.
  assert(toLegacyIndex(fromLegacyIndex(0)) == 0 && toLegacyIndex(fromLegacyIndex(1)) == 1);
  for (int mv = 1000; mv <= 2200; mv += 10) {
    const auto level = nearestLevel(mv);
    for (int j = 0; j < kLevels; ++j) {
      const int d = kLevelMv[level] - mv, e = kLevelMv[j] - mv;
      assert((d < 0 ? -d : d) <= (e < 0 ? -e : e));
    }
  }
  std::puts("black_depth: PASS");
  return 0;
}
