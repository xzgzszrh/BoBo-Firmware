#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "reading/ReadingStatsCore.h"

namespace pet::rules {
// Largest member count a ledger file may hold (a load sanity limit). Rolling
// compaction (PetStore.cpp, BPET2) keeps real ledgers far below it: at kCompactAt
// members the oldest dates fold into a base value until kCompactTarget remain, so
// at most three rewards a day never reach a hard stop.
inline constexpr size_t kMaxEvents = 4096;
inline constexpr size_t kCompactAt = 1024;
inline constexpr size_t kCompactTarget = 768;
inline constexpr size_t kKey = 15;          // e.g. read.2026-11-21
inline constexpr size_t kUuid = 36;
enum class Event { Care, Read, Chat };
inline uint8_t levelFor(uint32_t points) {
  constexpr uint32_t thresholds[] = {8, 24, 60, 120, 240, 420};
  uint8_t level = 0;
  for (auto threshold : thresholds) level += points >= threshold;
  return level;
}

inline bool isUuid(const char* p) {  // caller has checked the length
  for (size_t i = 0; i < kUuid; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (p[i] != '-') return false;
    } else if (!(p[i] >= '0' && p[i] <= '9') && !(p[i] >= 'a' && p[i] <= 'f')) {
      return false;
    }
  }
  return true;
}
inline bool makeKey(Event event, int32_t day, char (&key)[kKey + 1]) {
  if (day < 0 || day > readingstats::daysFromCivil(9999, 12, 31)) return false;
  int y, m, d;
  readingstats::civilFromDays(day, y, m, d);
  const char* prefix = event == Event::Care ? "care" : event == Event::Read ? "read" : "chat";
  return std::snprintf(key, sizeof(key), "%s.%04d-%02d-%02d", prefix, y, m, d) == static_cast<int>(kKey);
}
inline int decimal(const char* p, int len) {
  int v = 0;
  for (int i = 0; i < len; ++i) {
    if (p[i] < '0' || p[i] > '9') return -1;
    v = v * 10 + (p[i] - '0');
  }
  return v;
}
// A member's date must round-trip (no Feb 31).
inline unsigned memberPoints(const char* key) {
  const int y = decimal(key + 5, 4), m = decimal(key + 10, 2), d = decimal(key + 13, 2);
  if (key[9] != '-' || key[12] != '-' || y < 1970 || m < 1 || m > 12 || d < 1 || d > 31) return 0;
  int yy, mm, dd;
  readingstats::civilFromDays(readingstats::daysFromCivil(y, m, d), yy, mm, dd);
  if (yy != y || mm != m || dd != d) return 0;
  if (!std::memcmp(key, "read.", 5)) return 3;
  return (!std::memcmp(key, "care.", 5) || !std::memcmp(key, "chat.", 5)) ? 2 : 0;
}
}  // namespace pet::rules
