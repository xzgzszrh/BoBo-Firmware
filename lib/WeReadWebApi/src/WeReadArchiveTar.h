#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace WeReadArchive {
struct TarEntry {
  char name[128] = {};
  uint32_t size = 0;
  bool regular = false, end = false;
};
inline bool tarOctal(const uint8_t* field, size_t length, uint32_t& value) {
  value = 0;
  bool ended = false;
  for (size_t i = 0; i < length; ++i) {
    if (field[i] == 0 || field[i] == ' ') {
      if (value || field[i] == 0) ended = true;
      continue;
    }
    if (ended || field[i] < '0' || field[i] > '7' || value > (UINT32_MAX - 7) / 8) return false;
    value = value * 8 + field[i] - '0';
  }
  return true;
}
inline bool parseTarHeader(const uint8_t* bytes, size_t size, TarEntry& entry) {
  entry = {};
  if (size != 512) return false;
  bool zero = true;
  for (size_t i = 0; i < size; ++i) zero &= bytes[i] == 0;
  if (zero) {
    entry.end = true;
    return true;
  }
  uint32_t expected = 0, sum = 0;
  if (!tarOctal(bytes + 148, 8, expected) || !tarOctal(bytes + 124, 12, entry.size)) return false;
  for (size_t i = 0; i < size; ++i) sum += i >= 148 && i < 156 ? ' ' : bytes[i];
  if (sum != expected || entry.size > 8 * 1024 * 1024) return false;
  const size_t name = strnlen(reinterpret_cast<const char*>(bytes), 100);
  const bool ustar = !memcmp(bytes + 257, "ustar", 5);
  const size_t prefix = ustar ? strnlen(reinterpret_cast<const char*>(bytes + 345), 155) : 0;
  if (!name || name + prefix + (prefix ? 1 : 0) >= sizeof(entry.name)) return false;
  if (prefix) {
    memcpy(entry.name, bytes + 345, prefix);
    entry.name[prefix] = '/';
  }
  memcpy(entry.name + prefix + (prefix ? 1 : 0), bytes, name);
  entry.regular = bytes[156] == 0 || bytes[156] == '0';
  return entry.regular || bytes[156] == '5';
}
}  // namespace WeReadArchive
