#pragma once

// Host stand-in for GfxRenderer (test/arc_menu_host): a W x H canvas, 128 = untouched, 0 = black, 255 = white.
#include <cstdint>
#include <vector>

class GfxRenderer {
 public:
  GfxRenderer(int width, int height) : w(width), h(height), px(static_cast<size_t>(width) * height, 128) {}

  void fillRect(int x, int y, int fw, int fh, bool ink = true) const {
    for (int row = y; row < y + fh; ++row) {
      if (row < 0 || row >= h) continue;
      for (int col = x; col < x + fw; ++col)
        if (col >= 0 && col < w) px[static_cast<size_t>(row) * w + col] = ink ? 0 : 255;
    }
  }

  const int w, h;
  mutable std::vector<uint8_t> px;
};
