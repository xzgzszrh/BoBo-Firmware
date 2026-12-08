#pragma once

#include <SupportEvents.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace support {
inline constexpr char POLICY_VERSION[] = "2026-10-15";
inline constexpr size_t MAX_BODY = 16384;
inline constexpr size_t MAX_SNAPSHOT = 4096;
inline constexpr size_t MAX_DESCRIPTION = 512;
inline constexpr const char* CATEGORIES[] = {"general", "weread", "network", "crash", "storage", "other"};

inline void wipe(void* data, size_t size) {
  volatile unsigned char* p = static_cast<volatile unsigned char*>(data);
  while (size--) *p++ = 0;
}

// Input is keyboard-produced UTF-8; preserve code-point boundaries in review rows.
inline size_t reviewPrefixBytes(const char* text, size_t remaining, size_t limit) {
  size_t size = remaining < limit ? remaining : limit;
  while (size < remaining && size > 0 && (static_cast<unsigned char>(text[size]) & 0xc0) == 0x80) --size;
  return size;
}

struct Consent {
  bool diagnostics = false;
  bool wereadToken = false;
  void reset() { diagnostics = wereadToken = false; }
};

inline bool validTicketId(const char* s) {
  const size_t n = s ? strlen(s) : 0;
  if (!n || n > 80) return false;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
      return false;
  }
  return true;
}
}  // namespace support
