#pragma once

#include <HalMemory.h>

#include <cstdint>

class GfxRenderer;

namespace poster {

// A BMP scaled down to 1 bit with a 4x4 ordered dither (1 = black), rows of
// (w + 7) / 8 bytes in PSRAM. The UI refreshes in black and white (FAST), so
// the four gray levels become patterns instead of all going black.
struct Thumb {
  uint16_t w = 0, h = 0;
  HalMemory::PsramBuffer bits;
  bool valid() const { return w && h && bits; }
};

// Fits `path` into maxW x maxH, aspect kept, never enlarged. upright: the file
// holds a landscape poster turned 90° clockwise; the thumbnail shows it the
// right way up (landscape). Reads the file once, row by row (two row buffers
// and one line of sums, no full-size copy).
bool makeThumb(const char* path, int maxW, int maxH, bool upright, Thumb& out);
// Paints the black pixels at (x, y); white pixels are left as they are.
void drawThumb(const GfxRenderer& renderer, const Thumb& thumb, int x, int y);

}  // namespace poster
