#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// The 4 bpp ink canvas of GfxRenderer::setInkTarget / beginUiInk and HalDisplay::displayInk4: the panel's physical
// layout, width / 2 bytes per row, even x in the low nibble, 0 = no ink .. 15 = full ink. Byte i of the 1-bit frame
// (8 pixels, most significant bit leftmost, 1 = white) covers canvas bytes 4i .. 4i + 3. No dependency on the
// renderer, so the host tests use it as it is.
namespace inkCanvas {

// Ink from this level up prints black on the 1-bit frame: 25 % coverage, the black/white rule of the UI text (a
// 2-bit glyph's level 1 is ink 5; glyphBitmap::draw4's default) and the 1-bit page SiFli's panel keeps for a grey one.
inline constexpr uint8_t kBlackMin = 5;

// Canvas byte -> 2 bits: the low nibble prints black (bit 1), the high nibble (bit 0).
struct BlackPairs {
  uint8_t v[256];
  constexpr BlackPairs() : v() {
    for (int b = 0; b < 256; ++b) {
      v[b] = static_cast<uint8_t>((((b & 0x0F) >= kBlackMin) << 1) | ((b >> 4) >= kBlackMin));
    }
  }
};
inline constexpr BlackPairs kBlackPairs{};

// The frame bits (1 = prints black) of the 8 pixels in canvas bytes q[0] .. q[3].
inline uint8_t blackBits(const uint8_t* q) {
  return static_cast<uint8_t>((kBlackPairs.v[q[0]] << 6) | (kBlackPairs.v[q[1]] << 4) | (kBlackPairs.v[q[2]] << 2) |
                              kBlackPairs.v[q[3]]);
}

// Any ink in the 8 pixels (one 32-bit load: the merges below visit every frame byte).
inline bool any(const uint8_t* q) {
  uint32_t word;
  memcpy(&word, q, sizeof(word));
  return word != 0;
}

// Ink of physical pixel (x, y).
inline uint8_t at(const uint8_t* ink, const int stride, const int x, const int y) {
  const uint8_t b = ink[static_cast<size_t>(y) * stride + (x >> 1)];
  return (x & 1) ? static_cast<uint8_t>(b >> 4) : static_cast<uint8_t>(b & 0x0F);
}

// No ink in the physical rectangle [x0, x1] x [y0, y1] (inclusive, inside the panel).
inline void clearRect(uint8_t* ink, const int stride, const int x0, const int y0, const int x1, const int y1) {
  if (x0 > x1 || y0 > y1) return;
  for (int y = y0; y <= y1; ++y) {
    uint8_t* row = ink + static_cast<size_t>(y) * stride;
    int a = x0;
    int b = x1;
    if (a & 1) {  // odd x: the high nibble of its byte
      row[a >> 1] &= 0x0F;
      ++a;
    }
    if (a > b) continue;
    if (!(b & 1)) {  // even x: the low nibble of its byte
      row[b >> 1] &= 0xF0;
      --b;
    }
    if (a <= b) memset(row + (a >> 1), 0, static_cast<size_t>((b - a) >> 1) + 1);
  }
}

// The black-and-white page a canvas over a frame stands for: black wherever the ink prints black.
inline void merge(uint8_t* frame, const uint8_t* ink, const uint32_t frameBytes) {
  for (uint32_t i = 0; i < frameBytes; ++i) {
    const uint8_t* q = ink + 4 * static_cast<size_t>(i);
    if (any(q)) frame[i] = static_cast<uint8_t>(frame[i] & ~blackBits(q));
  }
}

// merge() undone: the frame without the text the canvas holds. Exact where nothing black lay under black text before
// it was drawn (text goes to the canvas only); such a pixel comes back white and shows the text's own ink.
inline void unmerge(uint8_t* frame, const uint8_t* ink, const uint32_t frameBytes) {
  for (uint32_t i = 0; i < frameBytes; ++i) {
    const uint8_t* q = ink + 4 * static_cast<size_t>(i);
    if (any(q)) frame[i] = static_cast<uint8_t>(frame[i] | blackBits(q));
  }
}

}  // namespace inkCanvas
