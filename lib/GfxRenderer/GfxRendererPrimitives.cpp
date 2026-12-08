// Geometric primitives: pixels, lines, rectangles (solid and dithered), arcs,
// rounded rectangles, polygons and 1bpp icons/images.
#include <bobo/log.h>
#include <cstdint>

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "../Memory/Memory.h"
#include "FontCacheManager.h"
#include "GfxRenderer.h"
#include "GfxRendererInternal.h"
#include "InkCanvas.h"

using gfxInternal::rotateCoordinates;

namespace {
// Round shapes are rasterized by pixel centers: a pixel is ink when its center lies inside the
// shape (about half covered). Doubled coordinates keep half-pixel radii exact, and every corner
// is the mirror image of the others.

// Largest r with r * r <= n.
int isqrt(const int n) {
  if (n <= 0) return 0;
  uint32_t rem = static_cast<uint32_t>(n);
  uint32_t root = 0;
  uint32_t bit = 1u << 30;
  while (bit > rem) bit >>= 2;
  while (bit != 0) {
    if (rem >= root + bit) {
      rem -= root + bit;
      root = (root >> 1) + bit;
    } else {
      root >>= 1;
    }
    bit >>= 2;
  }
  return static_cast<int>(root);
}

// Doubled corner radius of a rounded rect. Four corners share each side; fewer may each take the
// whole short side. A radius within half a pixel of that limit is drawn fully round, so the d / 2
// that circles and stadiums pass also rounds odd sizes completely.
int cornerDiameter(const int width, const int height, const int radius, const bool fourCorners) {
  constexpr int kMaxSide = 1 << 14;  // keeps r2 * r2 within int
  if (radius <= 0 || width <= 0 || height <= 0) return 0;
  const int side = std::min({width, height, kMaxSide});
  const int limit = fourCorners ? side : 2 * side;
  const int r2 = 2 * std::min(radius, limit);
  return r2 + 1 >= limit ? limit : r2;
}

// Pixels a corner of doubled radius r2 cuts from the row (or column) k pixels in from the edge;
// 0 past the corner.
int cornerInset(const int r2, const int k) {
  const int v = r2 - (2 * k + 1);
  if (v <= 0) return 0;
  return (r2 - isqrt(r2 * r2 - v * v)) / 2;
}

struct RowInsets {
  int left;
  int right;
};

// Corner insets of one row of a rounded rect that is height rows tall.
RowInsets rowInsets(const int height, const int r2, const bool topLeft, const bool topRight, const bool bottomLeft,
                    const bool bottomRight, const int row) {
  const int top = cornerInset(r2, row);
  const int bottom = cornerInset(r2, height - 1 - row);
  return {std::max(topLeft ? top : 0, bottomLeft ? bottom : 0), std::max(topRight ? top : 0, bottomRight ? bottom : 0)};
}

constexpr int kMaxArcRadius = 1 << 14;

// Last pixel offset on row dy of a quarter disc of radius + 0.5 around a pixel center: each axis
// keeps radius + 1 pixels and the rim has no one-pixel tip.
int arcReach(const int radius, const int dy) {
  const int d = 2 * radius + 1;
  return isqrt(d * d - 4 * dy * dy) / 2;
}
}  // namespace

// IMPORTANT: This function is in critical rendering path and is called for every pixel. Please keep it as simple and
// efficient as possible.
void GfxRenderer::drawPixel(const int x, const int y, const bool state) const {
  if (x < clipLeft_ || y < clipTop_ || x >= clipRight_ || y >= clipBottom_) return;
  int phyX = 0;
  int phyY = 0;

  // Note: this call should be inlined for better performance
  rotateCoordinates(orientation, x, y, &phyX, &phyY, panelWidth, panelHeight);

  // Bounds checking against runtime panel dimensions
  if (phyX < 0 || phyX >= panelWidth || phyY < 0 || phyY >= panelHeight) {
    LOG_ERR("GFX", "!! Outside range (%d, %d) -> (%d, %d)", x, y, phyX, phyY);
    return;
  }

  // Tiled grayscale: redirect writes to the strip scratch and clip to the
  // current band. Single predictable branch on the hot per-pixel path.
  uint8_t* target = frameBuffer;
  uint32_t rowY = static_cast<uint32_t>(phyY);
  if (_stripActive) {
    if (phyY < _stripY0 || phyY >= _stripY0 + _stripRows) {
      return;  // pixel outside the band currently being rendered
    }
    target = _stripBuf;
    rowY = static_cast<uint32_t>(phyY - _stripY0);
  }

  // Calculate byte position and bit position
  const uint32_t byteIndex = rowY * panelWidthBytes + (phyX / 8);
  const uint8_t bitPosition = 7 - (phyX % 8);  // MSB first

  if (state) {
    target[byteIndex] &= ~(1 << bitPosition);  // Clear bit
  } else {
    target[byteIndex] |= 1 << bitPosition;  // Set bit
  }
}

void GfxRenderer::drawLine(int x1, int y1, int x2, int y2, const bool state) const {
  if (fontCacheManager_ && fontCacheManager_->isScanning()) return;
  if (x1 == x2) {
    if (y2 < y1) {
      std::swap(y1, y2);
    }
    for (int y = y1; y <= y2; y++) {
      drawPixel(x1, y, state);
    }
  } else if (y1 == y2) {
    if (x2 < x1) {
      std::swap(x1, x2);
    }
    for (int x = x1; x <= x2; x++) {
      drawPixel(x, y1, state);
    }
  } else {
    // Bresenham's line algorithm — integer arithmetic only
    int dx = x2 - x1;
    int dy = y2 - y1;
    int sx = (dx > 0) ? 1 : -1;
    int sy = (dy > 0) ? 1 : -1;
    dx = sx * dx;  // abs
    dy = sy * dy;  // abs

    int err = dx - dy;
    while (true) {
      drawPixel(x1, y1, state);
      if (x1 == x2 && y1 == y2) break;
      int e2 = 2 * err;
      if (e2 > -dy) {
        err -= dy;
        x1 += sx;
      }
      if (e2 < dx) {
        err += dx;
        y1 += sy;
      }
    }
  }
}

void GfxRenderer::drawLine(int x1, int y1, int x2, int y2, const int lineWidth, const bool state) const {
  for (int i = 0; i < lineWidth; i++) {
    drawLine(x1, y1 + i, x2, y2 + i, state);
  }
}

void GfxRenderer::drawRect(const int x, const int y, const int width, const int height, const bool state) const {
  drawLine(x, y, x + width - 1, y, state);
  drawLine(x + width - 1, y, x + width - 1, y + height - 1, state);
  drawLine(x + width - 1, y + height - 1, x, y + height - 1, state);
  drawLine(x, y, x, y + height - 1, state);
}

// Border is inside the rectangle
void GfxRenderer::drawRect(const int x, const int y, const int width, const int height, const int lineWidth,
                           const bool state) const {
  // Keep the border inside [x, x+width) like the thin overload: the previous
  // right/bottom edges at x+width / y+height sat one pixel outside the rect,
  // so stroked boxes looked shifted against fills computed from the rect.
  for (int i = 0; i < lineWidth; i++) {
    drawLine(x + i, y + i, x + width - 1 - i, y + i, state);
    drawLine(x + width - 1 - i, y + i, x + width - 1 - i, y + height - 1 - i, state);
    drawLine(x + width - 1 - i, y + height - 1 - i, x + i, y + height - 1 - i, state);
    drawLine(x + i, y + height - 1 - i, x + i, y + i, state);
  }
}

void GfxRenderer::drawArc(const int maxRadius, const int cx, const int cy, const int xDir, const int yDir,
                          const int lineWidth, const bool state) const {
  if (maxRadius <= 0 || lineWidth <= 0) {
    return;
  }

  // Quarter ring around the center of pixel (cx, cy), by pixel centers like fillArc: radius + 1
  // pixels along each axis, the outer lineWidth of them inked.
  const int radius = std::min(maxRadius, kMaxArcRadius);
  const int hole = 2 * (radius - lineWidth) + 1;  // doubled radius of the part left blank
  for (int dy = 0; dy <= radius; ++dy) {
    const int reach = arcReach(radius, dy);
    const int first = hole > 0 && 2 * dy < hole ? isqrt(hole * hole - 4 * dy * dy) / 2 + 1 : 0;
    if (first > reach) {
      continue;
    }
    const int x0 = cx + xDir * first;
    const int x1 = cx + xDir * reach;
    fillRect(std::min(x0, x1), cy + yDir * dy, reach - first + 1, 1, state);
  }
}

// Border is inside the rectangle, rounded corners
void GfxRenderer::drawRoundedRect(const int x, const int y, const int width, const int height, const int lineWidth,
                                  const int cornerRadius, bool state) const {
  drawRoundedRect(x, y, width, height, lineWidth, cornerRadius, true, true, true, true, state);
}

// Border is inside the rectangle, rounded corners
void GfxRenderer::drawRoundedRect(const int x, const int y, const int width, const int height, const int lineWidth,
                                  const int cornerRadius, bool roundTopLeft, bool roundTopRight, bool roundBottomLeft,
                                  bool roundBottomRight, bool state) const {
  if (lineWidth <= 0 || width <= 0 || height <= 0) {
    return;
  }

  const int r2 = cornerDiameter(width, height, cornerRadius, true);
  if (r2 <= 0) {
    drawRect(x, y, width, height, lineWidth, state);
    return;
  }

  // The border is the shape minus a concentric copy inset by the stroke, so it keeps its width
  // around the corners and its inner corners stay round while the radius exceeds the stroke.
  const int stroke = std::min(lineWidth, (std::min(width, height) + 1) / 2);
  const int innerW = width - 2 * stroke;
  const int innerH = height - 2 * stroke;
  const int innerR2 = std::max(r2 - 2 * stroke, 0);
  const int corner = r2 / 2;
  // A corner that is not rounded is left open, and so is a side between two of them.
  const bool allCorners = roundTopLeft && roundTopRight && roundBottomLeft && roundBottomRight;
  const bool leftSide = roundTopLeft || roundBottomLeft;
  const bool rightSide = roundTopRight || roundBottomRight;
  const auto paint = [&](const int row, const int from, const int to) {
    if (allCorners) {
      if (from < to) fillRect(x + from, y + row, to - from, 1, state);
      return;
    }
    const bool top = row < corner;
    const bool bottom = row >= height - corner;
    const bool left = top ? roundTopLeft : bottom ? roundBottomLeft : leftSide;
    const bool right = top ? roundTopRight : bottom ? roundBottomRight : rightSide;
    const bool middle = (row < stroke && (roundTopLeft || roundTopRight)) ||
                        (row >= height - stroke && (roundBottomLeft || roundBottomRight));
    const bool zones[3] = {left, middle, right};
    const int edges[4] = {0, corner, width - corner, width};
    for (int i = 0; i < 3; ++i) {
      const int a = std::max(from, edges[i]);
      const int b = std::min(to, edges[i + 1]);
      if (zones[i] && a < b) fillRect(x + a, y + row, b - a, 1, state);
    }
  };

  // Rows clear of the corners and of the top and bottom strokes are just the two side bands.
  const int sidesTop = std::max(corner, stroke);
  const int sidesBottom = height - sidesTop;
  for (int row = 0; row < height; ++row) {
    if (row >= sidesTop && row < sidesBottom) {
      if (leftSide) fillRect(x, y + row, stroke, sidesBottom - row, state);
      if (rightSide) fillRect(x + width - stroke, y + row, stroke, sidesBottom - row, state);
      row = sidesBottom - 1;
      continue;
    }
    const RowInsets outer = rowInsets(height, r2, roundTopLeft, roundTopRight, roundBottomLeft, roundBottomRight, row);
    const int innerRow = row - stroke;
    if (innerW <= 0 || innerRow < 0 || innerRow >= innerH) {
      paint(row, outer.left, width - outer.right);
      continue;
    }
    const RowInsets inner =
        rowInsets(innerH, innerR2, roundTopLeft, roundTopRight, roundBottomLeft, roundBottomRight, innerRow);
    paint(row, outer.left, stroke + inner.left);
    paint(row, width - stroke - inner.right, width - outer.right);
  }
}

void GfxRenderer::fillRect(const int x, const int y, const int width, const int height, const bool state) const {
  if (state) {
    fillRectImpl<Color::Black>(x, y, width, height);
  } else {
    fillRectImpl<Color::White>(x, y, width, height);
  }
}

// NOTE: Those are in critical path, and need to be templated to avoid runtime checks for every pixel.
// Any branching must be done outside the loops to avoid performance degradation.
// Only the dithered grays are specialized; solid colors go through drawPixel().
template <>
void GfxRenderer::drawPixelDither<Color::LightGray>(const int x, const int y) const {
  drawPixel(x, y, x % 2 == 0 && y % 2 == 0);
}

template <>
void GfxRenderer::drawPixelDither<Color::DarkGray>(const int x, const int y) const {
  drawPixel(x, y, (x + y) % 2 == 0);  // TODO: maybe find a better pattern?
}

void GfxRenderer::fillRectDither(const int x, const int y, const int width, const int height, Color color) const {
  switch (color) {
    case Color::Clear:
      break;
    case Color::Black:
      fillRectImpl<Color::Black>(x, y, width, height);
      break;
    case Color::White:
      fillRectImpl<Color::White>(x, y, width, height);
      break;
    case Color::LightGray:
      fillRectImpl<Color::LightGray>(x, y, width, height);
      break;
    case Color::DarkGray:
      fillRectImpl<Color::DarkGray>(x, y, width, height);
      break;
  }
}

template <Color C>
void GfxRenderer::fillRectImpl(const int x, const int y, const int width, const int height) const {
  if constexpr (C == Color::Clear) return;
  if (width <= 0 || height <= 0) return;
  if (fontCacheManager_ && fontCacheManager_->isScanning()) return;

  // Clip in logical space.
  const int screenW = getScreenWidth();
  const int screenH = getScreenHeight();
  const int lx0 = std::max({0, x, clipLeft_});
  const int ly0 = std::max({0, y, clipTop_});
  const int lx1 = std::min({screenW, x + width, clipRight_});
  const int ly1 = std::min({screenH, y + height, clipBottom_});
  if (lx0 >= lx1 || ly0 >= ly1) return;

  // Rotate the two opposing logical corners into physical-framebuffer space.
  // The bounding rect in physical space is the rect we need to fill — rotation
  // is rigid (no shear/stretch) so the bbox of the two corners IS the rect.
  int paX, paY, pbX, pbY;
  rotateCoordinates(orientation, lx0, ly0, &paX, &paY, panelWidth, panelHeight);
  rotateCoordinates(orientation, lx1 - 1, ly1 - 1, &pbX, &pbY, panelWidth, panelHeight);

  const int phyX0 = std::min(paX, pbX);
  const int phyX1 = std::max(paX, pbX);  // inclusive
  int phyY0 = std::min(paY, pbY);
  int phyY1 = std::max(paY, pbY);

  // Strip mode: clip Y range to the active band and redirect writes.
  uint8_t* target = getWriteTarget();
  const int originY = getWriteOriginY();
  const int writeRows = getWriteRows();
  phyY0 = std::max(phyY0, originY);
  phyY1 = std::min(phyY1, originY + writeRows - 1);
  if (phyY0 > phyY1) return;
  // System-wide text AA (beginUiInk): a fill covers the text the canvas holds there, as it does on the frame.
  if (uiInk_ && inkTarget_) inkCanvas::clearRect(inkTarget_, panelWidth / 2, phyX0, phyY0, phyX1, phyY1);

  // Bit/byte layout: MSB-first within a byte, so phyX → bit (7 - (phyX & 7)).
  // Head and tail masks cover only the in-rect bits of the first/last byte.
  const int byteStart = phyX0 >> 3;
  const int byteEnd = phyX1 >> 3;  // inclusive
  const uint8_t headMask = static_cast<uint8_t>(0xFFu >> (phyX0 & 7));
  const uint8_t tailMask = static_cast<uint8_t>(0xFFu << (7 - (phyX1 & 7)));
  const int32_t panelStride = static_cast<int32_t>(panelWidthBytes);

  if constexpr (C == Color::Black || C == Color::White) {
    // Solid fill. Framebuffer: 0 = black, 1 = white.
    const uint8_t fillByte = (C == Color::Black) ? 0x00u : 0xFFu;
    for (int py = phyY0; py <= phyY1; ++py) {
      uint8_t* row = target + static_cast<int32_t>(py - originY) * panelStride;
      if (byteStart == byteEnd) {
        const uint8_t mask = headMask & tailMask;
        if constexpr (C == Color::Black) {
          row[byteStart] &= static_cast<uint8_t>(~mask);
        } else {
          row[byteStart] |= mask;
        }
      } else {
        if constexpr (C == Color::Black) {
          row[byteStart] &= static_cast<uint8_t>(~headMask);
          if (byteEnd > byteStart + 1) {
            memset(row + byteStart + 1, fillByte, byteEnd - byteStart - 1);
          }
          row[byteEnd] &= static_cast<uint8_t>(~tailMask);
        } else {
          row[byteStart] |= headMask;
          if (byteEnd > byteStart + 1) {
            memset(row + byteStart + 1, fillByte, byteEnd - byteStart - 1);
          }
          row[byteEnd] |= tailMask;
        }
      }
    }
  } else {
    // Dither (LightGray / DarkGray). Both patterns have period 2 in logical
    // (x, y), so per physical row we precompute one byte that represents the
    // pattern across an 8-pixel stretch — every full byte in the row uses
    // that same value.
    //
    // dlxPerPhyX / dlyPerPhyX: how logical (x, y) change as phyX increments
    // along a physical row. Derived from inverting rotateCoordinates.
    int dlxPerPhyX = 0, dlyPerPhyX = 0;
    switch (orientation) {
      case Portrait:
        dlxPerPhyX = 0;
        dlyPerPhyX = 1;
        break;
      case PortraitInverted:
        dlxPerPhyX = 0;
        dlyPerPhyX = -1;
        break;
      case LandscapeClockwise:
        dlxPerPhyX = -1;
        dlyPerPhyX = 0;
        break;
      case LandscapeCounterClockwise:
        dlxPerPhyX = 1;
        dlyPerPhyX = 0;
        break;
    }

    // The dither pattern has period 2 in logical space, and each orientation
    // maps py to logical coords with a fixed parity relationship. The
    // blackMask byte therefore repeats with period 2 in py. Precompute both
    // variants outside the row loop to eliminate the per-row switch + 8-bit
    // construction loop.
    uint8_t blackMasks[2];
    for (int parityIdx = 0; parityIdx < 2; ++parityIdx) {
      const int samplePy = phyY0 + parityIdx;
      int lxBase = 0, lyBase = 0;
      switch (orientation) {
        case Portrait:
          lxBase = panelHeight - 1 - samplePy;
          lyBase = byteStart * 8;
          break;
        case PortraitInverted:
          lxBase = samplePy;
          lyBase = panelWidth - 1 - byteStart * 8;
          break;
        case LandscapeClockwise:
          lxBase = panelWidth - 1 - byteStart * 8;
          lyBase = panelHeight - 1 - samplePy;
          break;
        case LandscapeCounterClockwise:
          lxBase = byteStart * 8;
          lyBase = samplePy;
          break;
      }
      uint8_t mask = 0;
      for (int b = 0; b < 8; ++b) {
        const int lx = lxBase + b * dlxPerPhyX;
        const int ly = lyBase + b * dlyPerPhyX;
        bool isBlack;
        if constexpr (C == Color::LightGray) {
          isBlack = ((lx & 1) == 0) && ((ly & 1) == 0);
        } else {  // DarkGray
          isBlack = (((lx + ly) & 1) == 0);
        }
        if (isBlack) mask |= static_cast<uint8_t>(1u << (7 - b));
      }
      blackMasks[samplePy & 1] = mask;
    }

    for (int py = phyY0; py <= phyY1; ++py) {
      const uint8_t blackMask = blackMasks[py & 1];
      const uint8_t whiteMask = static_cast<uint8_t>(~blackMask);

      // Dither writes BOTH inks (the slow path called drawPixel for every
      // pixel — setting or clearing — so we must do the same). Inside the
      // rect mask: write whiteMask (1s where white, 0s where black). Outside
      // the rect mask: leave the framebuffer untouched.
      uint8_t* row = target + static_cast<int32_t>(py - originY) * panelStride;
      if (byteStart == byteEnd) {
        const uint8_t rectMask = headMask & tailMask;
        row[byteStart] = static_cast<uint8_t>((row[byteStart] & ~rectMask) | (rectMask & whiteMask));
      } else {
        row[byteStart] = static_cast<uint8_t>((row[byteStart] & ~headMask) | (headMask & whiteMask));
        if (byteEnd > byteStart + 1) {
          // Period 2, so every full byte in this row is exactly whiteMask.
          memset(row + byteStart + 1, whiteMask, byteEnd - byteStart - 1);
        }
        row[byteEnd] = static_cast<uint8_t>((row[byteEnd] & ~tailMask) | (tailMask & whiteMask));
      }
    }
  }
}

template void GfxRenderer::fillRectImpl<Color::Black>(int, int, int, int) const;
template void GfxRenderer::fillRectImpl<Color::White>(int, int, int, int) const;
template void GfxRenderer::fillRectImpl<Color::LightGray>(int, int, int, int) const;
template void GfxRenderer::fillRectImpl<Color::DarkGray>(int, int, int, int) const;

void GfxRenderer::maskRoundedRectOutsideCorners(const int x, const int y, const int width, const int height,
                                                const int radius, const Color color) const {
  if (radius <= 0 || color == Color::Clear) {
    return;
  }

  // Exactly the corner pixels that fillRoundedRect leaves out for the same rect and radius.
  const int r2 = cornerDiameter(width, height, radius, true);
  for (int k = 0; k < r2 / 2; ++k) {
    const int inset = cornerInset(r2, k);
    if (inset <= 0) {
      break;
    }
    fillRectDither(x, y + k, inset, 1, color);
    fillRectDither(x + width - inset, y + k, inset, 1, color);
    fillRectDither(x, y + height - 1 - k, inset, 1, color);
    fillRectDither(x + width - inset, y + height - 1 - k, inset, 1, color);
  }
}

template <Color color>
void GfxRenderer::fillArc(const int maxRadius, const int cx, const int cy, const int xDir, const int yDir) const {
  if (maxRadius <= 0) return;

  if constexpr (color == Color::Clear) {
    return;
  }

  // Quarter disc of radius maxRadius + 0.5 around the center of pixel (cx, cy), by pixel centers.
  // Rows off screen are clipped by fillRectImpl.
  const int radius = std::min(maxRadius, kMaxArcRadius);
  for (int dy = 0; dy <= radius; ++dy) {
    const int reach = arcReach(radius, dy);
    fillRectDither(std::min(cx, cx + xDir * reach), cy + yDir * dy, reach + 1, 1, color);
  }
}

void GfxRenderer::fillRoundedRect(const int x, const int y, const int width, const int height, const int cornerRadius,
                                  const Color color) const {
  fillRoundedRect(x, y, width, height, cornerRadius, true, true, true, true, color);
}

void GfxRenderer::fillRoundedRect(const int x, const int y, const int width, const int height, const int cornerRadius,
                                  bool roundTopLeft, bool roundTopRight, bool roundBottomLeft, bool roundBottomRight,
                                  const Color color) const {
  if (width <= 0 || height <= 0) {
    return;
  }

  const bool anyCorner = roundTopLeft || roundTopRight || roundBottomLeft || roundBottomRight;
  const bool allCorners = roundTopLeft && roundTopRight && roundBottomLeft && roundBottomRight;
  const int r2 = anyCorner ? cornerDiameter(width, height, cornerRadius, allCorners) : 0;
  if (r2 <= 0) {
    fillRectDither(x, y, width, height, color);
    return;
  }

  // Corner rows one span each; the rows between them are one rectangle.
  const int corner = r2 / 2;
  const int bandTop = (roundTopLeft || roundTopRight) ? std::min(corner, height) : 0;
  const int bandBottom = height - ((roundBottomLeft || roundBottomRight) ? std::min(corner, height) : 0);
  for (int row = 0; row < height; ++row) {
    if (row >= bandTop && row < bandBottom) {
      fillRectDither(x, y + row, width, bandBottom - row, color);
      row = bandBottom - 1;
      continue;
    }
    const RowInsets inset = rowInsets(height, r2, roundTopLeft, roundTopRight, roundBottomLeft, roundBottomRight, row);
    const int span = width - inset.left - inset.right;
    if (span > 0) {
      fillRectDither(x + inset.left, y + row, span, 1, color);
    }
  }
}

void GfxRenderer::drawImage(const uint8_t bitmap[], const int x, const int y, const int width, const int height) const {
  int rotatedX = 0;
  int rotatedY = 0;
  rotateCoordinates(orientation, x, y, &rotatedX, &rotatedY, panelWidth, panelHeight);
  // Rotate origin corner
  switch (orientation) {
    case Portrait:
      rotatedY = rotatedY - height;
      break;
    case PortraitInverted:
      rotatedX = rotatedX - width;
      break;
    case LandscapeClockwise:
      rotatedY = rotatedY - height;
      rotatedX = rotatedX - width;
      break;
    case LandscapeCounterClockwise:
      break;
  }
  // TODO: Rotate bits
  display.drawImage(bitmap, rotatedX, rotatedY, width, height);
}

void GfxRenderer::drawIcon(const uint8_t bitmap[], const int x, const int y, const int size) const {
  // Plot the icon pixel-by-pixel through drawPixel (which applies the orientation
  // transform) instead of the byte-aligned framebuffer blit. The blit snaps the
  // icon's position to 8px (one byte) along the rotated axis, which prevents it
  // from aligning with adjacent text; per-pixel plotting is pixel-precise.
  // Icons are square and 1bpp (MSB-first, bit==0 = ink). The (size-1-row, col)
  // mapping reproduces the Portrait orientation the blit produced; drawIcon is
  // only called by the UI themes, which all render in forced Portrait.
  const int rowBytes = (size + 7) / 8;
  for (int row = 0; row < size; row++) {
    for (int col = 0; col < size; col++) {
      const uint8_t bits = bitmap[row * rowBytes + (col >> 3)];
      const bool ink = ((bits >> (7 - (col & 7))) & 1) == 0;
      if (ink) {
        drawPixel(x + (size - 1 - row), y + col, true);
      }
    }
  }
}

void GfxRenderer::drawIconGray(const uint8_t bitmap[], const int x, const int y, const int size) const {
  // Levels come pre-filtered from scripts/generate_tab_icons.py. A black-and-white frame inks
  // dark gray and ink (about 37 % coverage and up) and leaves paper and light gray untouched, so
  // edges stay solid; dithered grays are for fills (fillRectDither).
  const int rowBytes = (size + 3) / 4;
  for (int row = 0; row < size; row++) {
    for (int col = 0; col < size; col++) {
      const uint8_t bits = bitmap[row * rowBytes + (col >> 2)];
      const int level = (bits >> (6 - (col & 3) * 2)) & 3;
      if (level >= 2) {
        drawPixel(x + col, y + row, true);
      }
    }
  }
}

void GfxRenderer::drawInkMask(const uint8_t mask[], const int x, const int y, const int width, const int height) const {
  // Runs of ink go through fillRect, which applies the clip, the orientation and strip targets.
  const int rowBytes = (width + 7) / 8;
  for (int row = 0; row < height; ++row) {
    const uint8_t* bits = mask + row * rowBytes;
    int col = 0;
    while (col < width) {
      while (col < width && ((bits[col >> 3] >> (7 - (col & 7))) & 1) == 0) ++col;
      const int start = col;
      while (col < width && ((bits[col >> 3] >> (7 - (col & 7))) & 1) != 0) ++col;
      if (col > start) {
        fillRect(x + start, y + row, col - start, 1, true);
      }
    }
  }
}

void GfxRenderer::fillPolygon(const int* xPoints, const int* yPoints, int numPoints, bool state) const {
  if (numPoints < 3) return;

  // Find bounding box
  int minY = yPoints[0], maxY = yPoints[0];
  for (int i = 1; i < numPoints; i++) {
    if (yPoints[i] < minY) minY = yPoints[i];
    if (yPoints[i] > maxY) maxY = yPoints[i];
  }

  // Clip to screen
  if (minY < 0) minY = 0;
  if (maxY >= getScreenHeight()) maxY = getScreenHeight() - 1;

  // Allocate node buffer for scanline algorithm
  auto nodeX = makeUniqueNoThrow<int[]>(numPoints);
  if (!nodeX) {
    LOG_ERR("GFX", "!! Failed to allocate polygon node buffer");
    return;
  }

  // Scanline fill algorithm
  for (int scanY = minY; scanY <= maxY; scanY++) {
    int nodes = 0;

    // Find all intersection points with edges
    int j = numPoints - 1;
    for (int i = 0; i < numPoints; i++) {
      if ((yPoints[i] < scanY && yPoints[j] >= scanY) || (yPoints[j] < scanY && yPoints[i] >= scanY)) {
        // Calculate X intersection using fixed-point to avoid float. The edge
        // straddles scanY, so its endpoints differ in y and dy is never 0.
        const int dy = yPoints[j] - yPoints[i];
        nodeX[nodes++] = xPoints[i] + (scanY - yPoints[i]) * (xPoints[j] - xPoints[i]) / dy;
      }
      j = i;
    }

    // Sort nodes by X
    std::sort(nodeX.get(), nodeX.get() + nodes);

    // Fill between pairs of nodes
    for (int i = 0; i < nodes - 1; i += 2) {
      int startX = nodeX[i];
      int endX = nodeX[i + 1];

      // Clip to screen
      if (startX < 0) startX = 0;
      if (endX >= getScreenWidth()) endX = getScreenWidth() - 1;

      // Draw horizontal line
      for (int x = startX; x <= endX; x++) {
        drawPixel(x, scanY, state);
      }
    }
  }
}

bool GfxRenderer::rowHasInk(const int y, const int x0, const int x1) const {
  if (!frameBuffer || _stripActive) return false;
  for (int x = std::max(0, x0); x < x1; ++x) {
    int phyX = 0;
    int phyY = 0;
    rotateCoordinates(orientation, x, y, &phyX, &phyY, panelWidth, panelHeight);
    if (phyX < 0 || phyX >= panelWidth || phyY < 0 || phyY >= panelHeight) continue;
    // A cleared bit is black (drawPixel).
    if (!(frameBuffer[static_cast<uint32_t>(phyY) * panelWidthBytes + phyX / 8] & (0x80u >> (phyX % 8)))) return true;
    if (uiInk_ && inkTarget_ && inkCanvas::at(inkTarget_, panelWidth / 2, phyX, phyY)) return true;  // its text
  }
  return false;
}
