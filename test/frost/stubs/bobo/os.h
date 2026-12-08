#pragma once
// Host double: the bobo-hal monotonic clock.
#include <chrono>
#include <cstdint>

namespace bobo::os {
inline uint32_t now_ms() {
  using namespace std::chrono;
  return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}
}  // namespace bobo::os
