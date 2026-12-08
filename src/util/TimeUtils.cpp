#include "TimeUtils.h"

#include <TrustedTime.h>

#include <cstdio>
#include <ctime>

namespace {
constexpr uint32_t VALID_CLOCK_THRESHOLD = 1704016800UL;  // 2024-01-01 at UTC+14

int32_t localOffsetSeconds(uint8_t encodedOffset) {
  int offsetQ = static_cast<int>(encodedOffset);
  if (offsetQ > 104) offsetQ = 48;
  return (offsetQ - 48) * 15 * 60;
}

bool formatLocalTime(const std::tm& local, const bool use12Hour, char* buffer, const size_t bufferSize) {
  if (!buffer || bufferSize < (use12Hour ? 9u : 6u)) return false;
  if (use12Hour) {
    const int hour12 = local.tm_hour % 12 == 0 ? 12 : local.tm_hour % 12;
    snprintf(buffer, bufferSize, "%d:%02d %s", hour12, local.tm_min, local.tm_hour >= 12 ? "PM" : "AM");
  } else {
    snprintf(buffer, bufferSize, "%02d:%02d", local.tm_hour, local.tm_min);
  }
  return true;
}
}  // namespace

bool TimeUtils::isClockValid() {
  const int64_t now = trustedtime::trustedNow();
  return now >= VALID_CLOCK_THRESHOLD;
}

bool TimeUtils::isClockValid(const uint32_t epochSeconds) { return epochSeconds >= VALID_CLOCK_THRESHOLD; }

uint32_t TimeUtils::getCurrentValidTimestamp() {
  const int64_t now = trustedtime::trustedNow();
  return now >= VALID_CLOCK_THRESHOLD && now <= UINT32_MAX ? static_cast<uint32_t>(now) : 0;
}

bool TimeUtils::getLocalDateTime(const uint32_t epochSeconds, std::tm& out) {
  const time_t epoch = static_cast<time_t>(epochSeconds);
  return static_cast<int64_t>(epoch) == epochSeconds && localtime_r(&epoch, &out);
}

bool TimeUtils::getLocalDateTime(const uint32_t epochSeconds, const uint8_t encodedOffset, std::tm& out) {
  const int64_t localSeconds = static_cast<int64_t>(epochSeconds) + localOffsetSeconds(encodedOffset);
  const time_t localTime = static_cast<time_t>(localSeconds);
  return static_cast<int64_t>(localTime) == localSeconds && gmtime_r(&localTime, &out);
}

bool TimeUtils::formatTime(const uint32_t epochSeconds, const uint8_t encodedOffset, const bool use12Hour, char* buffer,
                           const size_t bufferSize) {
  if (!isClockValid(epochSeconds)) return false;

  std::tm local{};
  if (!getLocalDateTime(epochSeconds, encodedOffset, local)) return false;

  return formatLocalTime(local, use12Hour, buffer, bufferSize);
}
