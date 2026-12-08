// bobo-hal ESP32 backend for <bobo/time.h>: newlib's time() / settimeofday(), which ESP-IDF keeps in step
// with SNTP and the RTC (HalClock). Included at the end of <bobo/time.h>; do not include directly.
#pragma once

#include <esp32-hal.h>  // Arduino core: millis / micros / delay / delayMicroseconds
#include <sys/time.h>

#include <ctime>

namespace bobo::time {

// The Arduino-shaped clock: Arduino's own functions (the same symbol, the same call).
using ::delay;
using ::delayMicroseconds;
using ::micros;
using ::millis;

BOBO_INLINE bool utcSeconds(int64_t& out) {
  out = static_cast<int64_t>(::time(nullptr));
  return out >= kValidUtcFloor;
}

BOBO_INLINE bool setUtcSeconds(int64_t utc) {
  timeval tv{};
  tv.tv_sec = static_cast<time_t>(utc);
  return settimeofday(&tv, nullptr) == 0;
}

}  // namespace bobo::time
