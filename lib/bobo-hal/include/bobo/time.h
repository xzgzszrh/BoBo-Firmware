// bobo-hal: wall clock and interval timing. The monotonic clock itself is bobo::os::now_ms() / now_us().
//
// Arduino-shaped clock: code written against Arduino's millis() / micros() / delay() /
// delayMicroseconds() moves to these, with exactly Arduino's types, so its unsigned long arithmetic, overloads and
// format strings stay as they were. The backend (<bobo_backend/time.h>) provides, in namespace bobo::time:
//   unsigned long millis();                  milliseconds since boot (wraps)
//   unsigned long micros();                  microseconds since boot (wraps)
//   void delay(uint32_t ms);                 block the calling task at least ms (lets other tasks run)
//   void delayMicroseconds(uint32_t us);     busy-wait us
// ESP32: Arduino's own four functions (using-declarations of the core's esp32-hal.h ones: the same function, the
// same call). Host: weak defaults in bobo_hal_host.cpp (steady clock); a test with a fake clock defines its own.
//
// BoBo keeps the wall clock in UTC and renders local time through a POSIX TZ rule (HalClock::setTimezone),
// so zones with daylight saving are right all year; there is deliberately no fixed "offset seconds" here.
#pragma once

#include <bobo/hal.h>
#include <bobo/os.h>

#include <cstdint>

namespace bobo::time {

// Any UTC time before 2025-01-01 counts as "never set" (same threshold as HalClock::isAvailable).
inline constexpr int64_t kValidUtcFloor = 1735689600LL;

// Seconds since 1970-01-01 UTC; false while the clock was never set.
BOBO_INLINE bool utcSeconds(int64_t& out);
BOBO_INLINE bool setUtcSeconds(int64_t utc);

// Elapsed time of a code section (no allocation; one 64-bit timestamp).
class Stopwatch {
 public:
  Stopwatch() : start_(bobo::os::now_us()) {}
  void restart() { start_ = bobo::os::now_us(); }
  uint32_t elapsedUs() const { return static_cast<uint32_t>(bobo::os::now_us() - start_); }
  uint32_t elapsedMs() const { return elapsedUs() / 1000u; }

 private:
  uint64_t start_;
};

}  // namespace bobo::time

#include <bobo_backend/time.h>
