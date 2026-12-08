#pragma once
// Host double: only FontDecompressor's resident-group path (large PSRAM boards)
// uses tinfl; the host reports no PSRAM, so this never inflates.
#include <cstddef>
#include <cstdint>

class InflateStream {
 public:
  bool init(bool) { return false; }
  void setSource(const uint8_t*, size_t) {}
  bool read(uint8_t*, size_t) { return false; }
};
