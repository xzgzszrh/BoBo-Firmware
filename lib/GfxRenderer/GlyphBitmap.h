#pragma once

#include <algorithm>
#include <cstdint>

// Glyph rasterizer that resolves orientation, clipping and framebuffer
// addressing once per glyph instead of once per pixel. It has no dependency
// on GfxRenderer so it can be unit-tested on the host.
namespace glyphBitmap {

// Framebuffer plane a glyph is painted into.
enum class Plane : uint8_t { BW, GrayLSB, GrayMSB, BWText };

// Position of glyph pixel (0, 0) plus the step for one move along the glyph's
// x and y axes, all in one coordinate space. The axes must describe an
// orthogonal unit rotation: each is +/-1 on exactly one component.
struct Frame {
  int x;
  int y;
  int dxX;
  int dxY;
  int dyX;
  int dyY;
};

// Where a glyph lands in physical framebuffer space.
struct Target {
  uint8_t* buffer;  // First byte of row originY (framebuffer or strip scratch)
  int width;        // Physical panel width in pixels
  int stride;       // Bytes per physical row
  int originY;      // First physical row held by buffer
  int rows;         // Number of physical rows held by buffer
  Frame frame;      // Physical placement of the glyph
};

// Half-open rectangle in glyph-local pixel coordinates.
struct Clip {
  int left;
  int top;
  int right;
  int bottom;
};

// Narrow [start, end) on one glyph axis so that base + i * step stays within
// [lower, upper). step is +1 or -1 because the transform is orthogonal.
inline void clipAxis(int base, int step, int lower, int upper, int& start, int& end) {
  if (step > 0) {
    start = std::max(start, lower - base);
    end = std::min(end, upper - base);
  } else {
    start = std::max(start, base - upper + 1);
    end = std::min(end, base - lower + 1);
  }
}

// Narrow a glyph-local clip so every kept pixel maps inside the half-open
// rectangle [left, right) x [top, bottom) of the space frame is expressed in.
// Which glyph axis runs along that space's x depends on the rotation:
// dxX != 0 means glyph x does. Runs twice per glyph, so it stays inline
// under -Os.
__attribute__((always_inline)) inline void clipToRect(const Frame& frame, int left, int top, int right, int bottom,
                                                      Clip& clip) {
  if (frame.dxX != 0) {
    clipAxis(frame.x, frame.dxX, left, right, clip.left, clip.right);
    clipAxis(frame.y, frame.dyY, top, bottom, clip.top, clip.bottom);
  } else {
    clipAxis(frame.x, frame.dyX, left, right, clip.top, clip.bottom);
    clipAxis(frame.y, frame.dxY, top, bottom, clip.left, clip.right);
  }
}

// Intersect a glyph-local clip with the glyph bounds, then with the panel width
// and the buffered row band. Returns false when nothing of the glyph remains.
__attribute__((always_inline)) inline bool clipGlyph(int width, int height, const Target& target, Clip& clip) {
  clip.left = std::max(clip.left, 0);
  clip.top = std::max(clip.top, 0);
  clip.right = std::min(clip.right, width);
  clip.bottom = std::min(clip.bottom, height);
  clipToRect(target.frame, 0, target.originY, target.width, target.originY + target.rows, clip);
  return clip.left < clip.right && clip.top < clip.bottom;
}

// Bit n set means 2bpp source value n is painted on `plane` (see draw()).
inline uint8_t twoBitLevels(Plane plane) {
  return plane == Plane::BWText ? 0x0c : plane == Plane::BW ? 0x0e : plane == Plane::GrayMSB ? 0x06 : 0x04;
}

// Keep pixel writes inline when decoding a group of four pixels.
__attribute__((always_inline)) inline void paint(uint8_t* buffer, int destination, uint8_t ink, uint8_t levels,
                                                 bool clearBits) {
  if ((levels & (1u << ink)) == 0) return;
  const uint8_t mask = 0x80u >> (destination & 7);
  if (clearBits)
    buffer[destination >> 3] &= static_cast<uint8_t>(~mask);
  else
    buffer[destination >> 3] |= mask;
}

// Paint a packed glyph into target.
//
// bitmap: rows are contiguous, MSB first, 1 or 2 bits per pixel; widths need
//   not be byte-aligned. 2bpp values are 0=white, 1=light gray, 2=dark gray,
//   3=black. 1bpp value 1 is ink.
// plane: which 2bpp values are painted. BW paints every non-white value and
//   honours state (true clears the bit, i.e. black). BWText uses at least 50%
//   coverage for crisp UI text in one refresh. The gray planes only ever
//   set bits, because there 0 means leave alone and 1 means update: MSB paints
//   both grays, LSB paints dark gray only. 1bpp glyphs paint ink with state on
//   every plane.
// Clipping happens before pixel decoding, so fully hidden glyphs cost nothing.
inline void draw(const uint8_t* bitmap, int width, int height, bool twoBit, Plane plane, bool state,
                 const Target& target, Clip clip) {
  // Bit n of levels set means source value n is painted.
  uint8_t levels = 0x02;
  bool clearBits = state;
  if (twoBit) {
    levels = twoBitLevels(plane);
    if (plane != Plane::BW && plane != Plane::BWText) clearBits = false;
  }

  if (!clipGlyph(width, height, target, clip)) return;

  // Walk the framebuffer as a flat bit index. One glyph column advances
  // stepX bits and one glyph row advances stepY bits; each is +/-1 for the
  // axis that maps to physical x, or +/-strideBits for physical y.
  const Frame& frame = target.frame;
  const int strideBits = target.stride * 8;
  const int stepX = frame.dxY * strideBits + frame.dxX;
  const int stepY = frame.dyY * strideBits + frame.dyX;
  int rowBit = (frame.y - target.originY) * strideBits + frame.x + clip.left * stepX + clip.top * stepY;
  for (int y = clip.top; y < clip.bottom; ++y, rowBit += stepY) {
    int source = y * width + clip.left;
    int destination = rowBit;
    int remaining = clip.right - clip.left;
    if (twoBit) {
      // Rows are bit-contiguous, not byte-padded. Align after any clipped prefix.
      while (remaining && (source & 3)) {
        paint(target.buffer, destination, (bitmap[source >> 2] >> (6 - (source & 3) * 2)) & 3, levels, clearBits);
        ++source;
        destination += stepX;
        --remaining;
      }
      while (remaining >= 4) {
        const uint8_t packed = bitmap[source >> 2];
        paint(target.buffer, destination, packed >> 6, levels, clearBits);
        paint(target.buffer, destination + stepX, (packed >> 4) & 3, levels, clearBits);
        paint(target.buffer, destination + 2 * stepX, (packed >> 2) & 3, levels, clearBits);
        paint(target.buffer, destination + 3 * stepX, packed & 3, levels, clearBits);
        source += 4;
        destination += 4 * stepX;
        remaining -= 4;
      }
    }
    // One-bit glyphs and the clipped tail use scalar decoding.
    while (remaining--) {
      const uint8_t ink = twoBit ? ((bitmap[source >> 2] >> (6 - (source & 3) * 2)) & 3)
                                 : ((bitmap[source >> 3] >> (7 - (source & 7))) & 1);
      paint(target.buffer, destination, ink, levels, clearBits);
      ++source;
      destination += stepX;
    }
  }
}

// Value of pixel i in a 4bpp glyph: two pixels per byte, high nibble first,
// 0 = white .. 15 = full ink.
inline uint8_t nibbleAt(const uint8_t* bitmap, int i) { return (bitmap[i >> 1] >> ((i & 1) ? 0 : 4)) & 0x0F; }

// The 2bpp level a 4bpp ink value stands for on the 1-bit planes. The 25%
// black/white threshold matches the 2bpp quantizer, so a 4bpp face prints at
// the same weight on a black/white frame.
inline uint8_t nibbleTo2Bit(uint8_t ink) { return ink < 5 ? 0 : ink < 8 ? 1 : ink < 12 ? 2 : 3; }

// draw() for a 4bpp glyph on a 1-bit plane: each value is reduced to the 2bpp
// level it stands for, then painted by the same plane rules. bwMinInk raises
// the BW plane's threshold (5 = the 2bpp rule): a page whose grays follow from
// a 16-level canvas inks only full-coverage pixels black, so its edges go
// white -> gray, never black -> gray (which GL16 drives through white).
inline void draw4(const uint8_t* bitmap, int width, int height, Plane plane, bool state, const Target& target,
                  Clip clip, uint8_t bwMinInk = 5) {
  const uint8_t levels = twoBitLevels(plane);
  const bool bwPlane = plane == Plane::BW || plane == Plane::BWText;
  const bool clearBits = bwPlane && state;
  const uint8_t bwMin = plane == Plane::BWText ? std::max<uint8_t>(bwMinInk, 8) : bwMinInk;

  if (!clipGlyph(width, height, target, clip)) return;

  const Frame& frame = target.frame;
  const int strideBits = target.stride * 8;
  const int stepX = frame.dxY * strideBits + frame.dxX;
  const int stepY = frame.dyY * strideBits + frame.dyX;
  int rowBit = (frame.y - target.originY) * strideBits + frame.x + clip.left * stepX + clip.top * stepY;
  for (int y = clip.top; y < clip.bottom; ++y, rowBit += stepY) {
    int source = y * width + clip.left;
    int destination = rowBit;
    for (int x = clip.left; x < clip.right; ++x, ++source, destination += stepX) {
      const uint8_t ink = nibbleAt(bitmap, source);
      if (!ink) continue;
      if (bwPlane) {
        if (ink >= bwMin) paint(target.buffer, destination, 3, levels, clearBits);
      } else {
        paint(target.buffer, destination, nibbleTo2Bit(ink), levels, clearBits);
      }
    }
  }
}

// Paint a glyph into a 4bpp ink canvas laid out like EPDiy's front buffer:
// target.stride is width / 2 bytes, even x in the low nibble, 0 = no ink and
// 15 = full ink. Overlapping glyphs keep the darker value. bpp is the glyph's
// 1, 2 or 4 bits per pixel; lower depths are scaled to the 0-15 range.
inline void drawInk4(const uint8_t* bitmap, int width, int height, int bpp, const Target& target, Clip clip) {
  if (!clipGlyph(width, height, target, clip)) return;

  // Flat pixel index, as draw() uses a flat bit index.
  const Frame& frame = target.frame;
  const int stridePx = target.stride * 2;
  const int stepX = frame.dxY * stridePx + frame.dxX;
  const int stepY = frame.dyY * stridePx + frame.dyX;
  int rowPx = (frame.y - target.originY) * stridePx + frame.x + clip.left * stepX + clip.top * stepY;
  for (int y = clip.top; y < clip.bottom; ++y, rowPx += stepY) {
    int source = y * width + clip.left;
    int destination = rowPx;
    for (int x = clip.left; x < clip.right; ++x, ++source, destination += stepX) {
      uint8_t ink;
      if (bpp == 4) {
        ink = nibbleAt(bitmap, source);
      } else if (bpp == 2) {
        ink = static_cast<uint8_t>(((bitmap[source >> 2] >> (6 - (source & 3) * 2)) & 3) * 5);
      } else {
        ink = ((bitmap[source >> 3] >> (7 - (source & 7))) & 1) ? 15 : 0;
      }
      if (!ink) continue;
      uint8_t& cell = target.buffer[destination >> 1];
      const int shift = (destination & 1) ? 4 : 0;
      if (ink > ((cell >> shift) & 0x0F)) cell = static_cast<uint8_t>((cell & ~(0x0F << shift)) | (ink << shift));
    }
  }
}

// The canvas under a glyph drawn white (system-wide text AA, GfxRenderer::beginUiInk): every pixel the glyph covers
// loses its ink, as a white glyph over black text erases it on the 1-bit frame. Same placement as drawInk4.
inline void clearInk4(const uint8_t* bitmap, int width, int height, int bpp, const Target& target, Clip clip) {
  if (!clipGlyph(width, height, target, clip)) return;

  const Frame& frame = target.frame;
  const int stridePx = target.stride * 2;
  const int stepX = frame.dxY * stridePx + frame.dxX;
  const int stepY = frame.dyY * stridePx + frame.dyX;
  int rowPx = (frame.y - target.originY) * stridePx + frame.x + clip.left * stepX + clip.top * stepY;
  for (int y = clip.top; y < clip.bottom; ++y, rowPx += stepY) {
    int source = y * width + clip.left;
    int destination = rowPx;
    for (int x = clip.left; x < clip.right; ++x, ++source, destination += stepX) {
      const bool covered = bpp == 4   ? nibbleAt(bitmap, source) != 0
                           : bpp == 2 ? ((bitmap[source >> 2] >> (6 - (source & 3) * 2)) & 3) != 0
                                      : ((bitmap[source >> 3] >> (7 - (source & 7))) & 1) != 0;
      if (!covered) continue;
      target.buffer[destination >> 1] &= static_cast<uint8_t>((destination & 1) ? 0x0F : 0xF0);
    }
  }
}

}  // namespace glyphBitmap
