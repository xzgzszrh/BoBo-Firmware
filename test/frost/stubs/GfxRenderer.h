#pragma once
// Host double: the GfxRenderer surface ui::frost::frostScreen uses (lib/GfxRenderer/GfxRenderer.h).
#include <cstdint>

class GfxRenderer {
 public:
  enum Orientation { Portrait, LandscapeClockwise, PortraitInverted, LandscapeCounterClockwise };
  Orientation orientation = Portrait;
  Orientation getOrientation() const { return orientation; }
  uint8_t* frame = nullptr;
  uint16_t width = 0;
  uint16_t height = 0;
  uint16_t widthBytes = 0;
  mutable int flattenCalls = 0;

  uint8_t* getFrameBuffer() const { return frame; }
  uint16_t getDisplayWidth() const { return width; }
  uint16_t getDisplayHeight() const { return height; }
  uint16_t getDisplayWidthBytes() const { return widthBytes; }
  void flattenUiInk() const { ++flattenCalls; }
};
