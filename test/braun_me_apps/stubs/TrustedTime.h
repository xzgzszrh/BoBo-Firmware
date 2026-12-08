#pragma once
// Host double: the trusted clock is whatever the test sets (0 = not set).
#include <cstdint>

namespace trustedtime {
inline int64_t& fakeNow() {
  static int64_t now = 0;
  return now;
}
inline int64_t trustedNow() { return fakeNow(); }
}  // namespace trustedtime
