#pragma once

#include <cstddef>
#include <cstdint>

class GfxRenderer;

// Frosted-glass backdrop for popup cards on a 1-bit panel: the frame becomes a blurred, lightened, sparsely
// dithered copy of itself (paper ~3.5 % ink, text a light grain, solid black capped near 34 %). The caller then
// draws its opaque card on top and shows the frame with a HALF refresh (every pixel may change). The page itself
// is gone from the frame: closing the card redraws it.
namespace ui::frost {

// Side of the square pixel cells whose ink coverage is blurred.
constexpr int kCellPx = 4;
// Box blur radius in cells; the box runs twice per axis (about a gaussian of 8 px).
constexpr int kBlurRadius = 2;

constexpr int cellCount(const int px) { return (px + kCellPx - 1) / kCellPx; }

// cellScratch for frostBits(): the coverage grid plus one blur line with its repeated edge cells.
constexpr size_t cellScratchBytes(const int widthPx, const int heightPx) {
  return static_cast<size_t>(cellCount(widthPx)) * static_cast<size_t>(cellCount(heightPx)) +
         static_cast<size_t>(cellCount(widthPx) > cellCount(heightPx) ? cellCount(widthPx) : cellCount(heightPx)) +
         2 * kBlurRadius;
}

// errScratch for frostBits(), in int16_t elements: two dither error rows with one pad pixel on each side.
constexpr size_t errScratchCount(const int widthPx) { return 2 * static_cast<size_t>(widthPx + 2); }

// How much of the page shows through. Card: under a popup card (paper ~3.5 % ink, text a light grain, black
// capped near 34 %). Light: the control center's sheet, paler (paper ~1 %, black capped near 12 %).
enum class Glass : uint8_t { Card, Light };

// Frosts a packed 1-bit image in place (rows strideBytes apart, most significant bit = leftmost pixel). Ink is a
// 0 bit when inkIsZeroBit (the GfxRenderer framebuffer), else a 1 bit. Bits right of widthPx in a row's last byte
// are kept. Deterministic; any orientation (the blur is isotropic).
void frostBits(uint8_t* bits, int widthPx, int heightPx, int strideBytes, bool inkIsZeroBit, uint8_t* cellScratch,
               int16_t* errScratch, Glass glass = Glass::Card);

// Frosts the renderer's framebuffer (physical panel layout) with PSRAM scratch that is freed before returning.
// Text the system text AA holds in its canvas is merged first (GfxRenderer::flattenUiInk), so the frame is black
// and white from here on. False, frame untouched, without a framebuffer or PSRAM scratch.
bool frostScreen(const GfxRenderer& renderer, Glass glass = Glass::Card);

// Copies the screen rows [top, bottom) (logical, current orientation) of `frame`, a whole framebuffer in panel
// layout (getBufferSize() bytes), into the renderer's framebuffer; the rest of it is left as it is.
void copyRows(const GfxRenderer& renderer, const uint8_t* frame, int top, int bottom);

}  // namespace ui::frost
