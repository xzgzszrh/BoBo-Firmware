#pragma once
// Host double: clocks for FontDecompressor.cpp.
#include <cstdint>

inline uint32_t& fakeMillis() {
  static uint32_t ms = 0;
  return ms;
}
inline uint32_t millis() { return fakeMillis(); }
inline uint32_t micros() { return fakeMillis() * 1000u; }
