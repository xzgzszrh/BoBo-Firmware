#pragma once
// Host double: only what GfxRenderer.h and GfxRendererPrimitives.cpp reference.
#include <cstdint>

class HalDisplay {
 public:
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
  enum class GrayscaleMode { Overlay };
  struct GrayscaleCapabilities {};
  static constexpr uint16_t DISPLAY_WIDTH = 800;
  static constexpr uint16_t DISPLAY_HEIGHT = 480;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;
  void drawImage(const uint8_t*, uint16_t, uint16_t, uint16_t, uint16_t) {}
};
