#pragma once
// Host double: what GfxRenderer.h, GfxRendererPrimitives.cpp, the renderer methods run_tests.py extracts and
// components/SystemTextAa.h reference. It records the refreshes it is asked for.
#include <cstdint>
#include <cstring>

class HalDisplay {
 public:
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
  enum class GrayscaleMode { Overlay };
  struct GrayscaleCapabilities {};
  static constexpr uint16_t DISPLAY_WIDTH = 800;
  static constexpr uint16_t DISPLAY_HEIGHT = 480;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;
  static constexpr uint8_t INK4_WAVE_DEFAULT = 0x12;
  static constexpr uint8_t INK4_WAVE_UI = 0x80;

  uint8_t* frame = nullptr;
  uint32_t frameBytes = 0;
  int bufferRefreshes = 0;
  int ink4Refreshes = 0;
  RefreshMode lastMode = FAST_REFRESH;
  uint8_t lastWave = 0;
  const uint8_t* lastInk = nullptr;
  bool inverted = false;

  void drawImage(const uint8_t*, uint16_t, uint16_t, uint16_t, uint16_t) {}
  void clearScreen(const uint8_t color) const {
    if (frame) memset(frame, color, frameBytes);
  }
  void displayBuffer(const RefreshMode mode, bool) {
    ++bufferRefreshes;
    lastMode = mode;
  }
  void displayBufferAsync(const RefreshMode mode) { displayBuffer(mode, false); }
  void displayInk4(const uint8_t* ink, const RefreshMode mode, const uint8_t wave) {
    ++ink4Refreshes;
    lastMode = mode;
    lastWave = wave;
    lastInk = ink;
  }
  void cleanupGrayscaleBuffers(const uint8_t*) {}
  bool isInverted() const { return inverted; }
  bool supportsInk4() const { return true; }
  static uint32_t lastInputAt() { return 0; }
};
