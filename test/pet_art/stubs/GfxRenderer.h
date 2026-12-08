#pragma once

#include <cassert>
#include <vector>

class GfxRenderer {
 public:
  explicit GfxRenderer(int edge) : edge(edge), pixels(edge * edge) {}

  void fillRect(int x, int y, int w, int h, bool ink) {
    assert(w > 0 && h > 0 && x >= 0 && y >= 0 && x + w <= edge && y + h <= edge);
    for (int row = y; row < y + h; ++row)
      for (int col = x; col < x + w; ++col) pixels[row * edge + col] = ink;
  }

  const int edge;
  std::vector<unsigned char> pixels;
};
