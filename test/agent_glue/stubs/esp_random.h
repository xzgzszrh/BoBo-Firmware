#pragma once
#include <cstddef>
#include <cstdint>
inline void esp_fill_random(void* out, size_t size) {
  static uint32_t seed = 12345;
  auto* p = static_cast<uint8_t*>(out);
  for (size_t i = 0; i < size; ++i) {
    seed = seed * 1103515245u + 12345u;
    p[i] = static_cast<uint8_t>(seed >> 16);
  }
}
