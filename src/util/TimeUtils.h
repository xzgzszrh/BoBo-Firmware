#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>

// Time helpers for the Reading Analytics suite.
//
// Local dates and day ordinals use the system timezone applied by Timezones,
// so reader analytics, standby faces and headers share the same day boundaries.
namespace TimeUtils {

// True when `epochSeconds` can represent a supported local time in any offset.
bool isClockValid();
bool isClockValid(uint32_t epochSeconds);

// Current epoch seconds if the clock is trustworthy, otherwise 0.
uint32_t getCurrentValidTimestamp();

// Convert a UTC epoch using the configured system timezone.
bool getLocalDateTime(uint32_t epochSeconds, std::tm& out);
// Explicit fixed-offset conversion, independent of the system timezone.
bool getLocalDateTime(uint32_t epochSeconds, uint8_t utcOffsetQuarterHoursBiased, std::tm& out);

// Caller-buffer formatting for UI hot paths.
bool formatTime(uint32_t epochSeconds, uint8_t utcOffsetQuarterHoursBiased, bool use12Hour, char* buffer,
                size_t bufferSize);

}  // namespace TimeUtils
