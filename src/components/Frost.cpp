#include "Frost.h"

#include <GfxRenderer.h>
#include <HalMemory.h>
#include <bobo/log.h>
#include <bobo/os.h>

#include <array>
#include <cstring>

// The per-row helpers below stay out of line so their loop state fits in registers: inlined into frostBits, -Os
// spills it to the stack.

namespace ui::frost {
namespace {

constexpr int kTaps = 2 * kBlurRadius + 1;
constexpr int kFull = 255 * 16;  // full ink in the dither's fixed point (density 0..255, x16)
constexpr int kHalf = kFull / 2;
constexpr uint8_t kBits4[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};

// e^-x by its series, so the density table is built at compile time.
constexpr double expNeg(const double x) {
  double term = 1.0;
  double sum = 1.0;
  for (int k = 1; k < 48; ++k) {
    term *= -x / k;
    sum += term;
  }
  return sum;
}

// Ink density for a blurred coverage, both 0..255: base + keep * (1 - e^(-3c)). Card: paper keeps a sparse
// grain, a text line turns light grey and solid black stops near a third. Light: about a third of that.
constexpr std::array<uint8_t, 256> makeDensity(const double base, const double keep) {
  constexpr double kCurve = 3.0;
  std::array<uint8_t, 256> lut{};
  for (int i = 0; i < 256; ++i) {
    const double v = base + keep * (1.0 - expNeg(kCurve * i / 255.0));
    lut[i] = static_cast<uint8_t>(v * 255.0 + 0.5);
  }
  return lut;
}
constexpr std::array<uint8_t, 256> kDensity = makeDensity(0.035, 0.32);
constexpr std::array<uint8_t, 256> kLightDensity = makeDensity(0.01, 0.12);

inline void addTo(int16_t& slot, const int v) { slot = static_cast<int16_t>(slot + v); }

// Adds one pixel row's ink to its row of cell counts, two cells per byte.
[[gnu::noinline]] void addRowInk(const uint8_t* row, uint8_t* cells, const int bytes, const uint8_t paper) {
  for (const uint8_t* end = row + bytes; row < end; ++row, cells += 2) {
    const unsigned ink = *row ^ paper;
    if (!ink) continue;
    cells[0] = static_cast<uint8_t>(cells[0] + kBits4[ink >> 4]);
    cells[1] = static_cast<uint8_t>(cells[1] + kBits4[ink & 15]);
  }
}

// Box blur of radius kBlurRadius along n cells `step` apart; the end cells repeat past the edges. line holds
// n + 2 * kBlurRadius cells.
[[gnu::noinline]] void boxLine(uint8_t* cells, const int n, const int step, uint8_t* line) {
  uint8_t* const mid = line + kBlurRadius;
  const uint8_t* src = cells;
  for (int i = 0; i < n; ++i, src += step) mid[i] = *src;
  for (int i = 1; i <= kBlurRadius; ++i) {
    mid[-i] = mid[0];
    mid[n - 1 + i] = mid[n - 1];
  }
  int sum = 0;
  for (int i = -kBlurRadius; i <= kBlurRadius; ++i) sum += mid[i];
  // (sum + 2) / 5 for sums up to 5 * 255, by multiply.
  const auto mean = [](const int s) { return static_cast<uint8_t>(((s + kTaps / 2) * 13108) >> 16); };
  static_assert(kTaps == 5, "mean() divides by 5");
  uint8_t* dst = cells;
  const uint8_t* leaving = line;
  const uint8_t* entering = line + kTaps;
  for (int i = 1; i < n; ++i, dst += step) {
    *dst = mean(sum);
    sum += *entering++ - *leaving++;
  }
  *dst = mean(sum);
}

// Adds a row's target density (x16) to err[0..w): density rows r0 and r1 weighted 8 - fy : fy, sampled between
// cell centres (pixel 1.5 of each cell's 4).
[[gnu::noinline]] void addTargetRow(int16_t* err, const int w, const uint8_t* r0, const uint8_t* r1, const int fy,
                                    const int cw) {
  const int fy0 = 8 - fy;
  int a = r0[0] * fy0 + r1[0] * fy;  // x8
  int16_t* e = err;
  int16_t* const end = err + w;
  for (int i = 0; i < 2 && e < end; ++i, ++e) addTo(*e, a * 2);
  int cx = 1;
  for (; cx < cw && end - e >= 4; ++cx, e += 4) {  // 1/8, 3/8, 5/8, 7/8 of the way from centre cx - 1 to cx
    const int b = r0[cx] * fy0 + r1[cx] * fy;
    const int step = 2 * (b - a);
    int v = 8 * a + (b - a);  // x64
    addTo(e[0], v >> 2);
    v += step;
    addTo(e[1], v >> 2);
    v += step;
    addTo(e[2], v >> 2);
    v += step;
    addTo(e[3], v >> 2);
    a = b;
  }
  if (cx < cw) {  // the frame ends between two centres
    const int b = r0[cx] * fy0 + r1[cx] * fy;
    for (int v = 8 * a + (b - a); e < end; ++e, v += 2 * (b - a)) addTo(*e, v >> 2);
    return;
  }
  for (; e < end; ++e) addTo(*e, a * 2);
}

// One row of Floyd-Steinberg scanning in direction D. cur holds the row's target plus the error from the row
// above; the next row's share is stored, not added, into nxt[0..w) (pad slots at -1 and w take what falls off the
// edge). The 7/16 share and the next row's open sums ride in registers. With q = e / 16 floored the shares are
// q, 3q and 5q below and the rest, 7q plus the remainder, to the right. The row was reset to paper, so ink toggles
// a bit.
template <int D>
[[gnu::noinline]] void ditherRow(uint8_t* row, const int16_t* cur, int16_t* nxt, const int w) {
  const int16_t* c = D > 0 ? cur : cur + w - 1;
  int16_t* n = D > 0 ? nxt - 1 : nxt + w;  // nxt below the previous pixel
  int carry = 0;   // the right share for pixel c
  int behind = 0;  // nxt below the previous pixel so far
  int here = 0;    // nxt below pixel c so far
  for (int i = 0; i < w; ++i, c += D, n += D) {
    int e = *c + carry;
    if (__builtin_expect(e >= kHalf, 0)) {
      const int x = static_cast<int>(c - cur);
      row[x >> 3] ^= static_cast<uint8_t>(0x80u >> (x & 7));
      e -= kFull;
    }
    const int q = e >> 4;
    carry = e - 9 * q;
    *n = static_cast<int16_t>(behind + 3 * q);
    behind = here + 5 * q;
    here = q;
  }
  *n = static_cast<int16_t>(behind);  // below the last pixel
}

}  // namespace

void frostBits(uint8_t* bits, const int widthPx, const int heightPx, const int strideBytes, const bool inkIsZeroBit,
               uint8_t* cellScratch, int16_t* errScratch, const Glass glass) {
  if (!bits || !cellScratch || !errScratch || widthPx <= 0 || heightPx <= 0 || strideBytes * 8 < widthPx) return;
  const int w = widthPx;
  const int h = heightPx;
  const int cw = cellCount(w);
  const int ch = cellCount(h);
  uint8_t* const grid = cellScratch;
  uint8_t* const line = cellScratch + static_cast<size_t>(cw) * ch;
  const int fullBytes = w / 8;
  const int tailBits = w % 8;
  const uint8_t tailMask = static_cast<uint8_t>(0xFF00u >> tailBits);  // the row's pixels in its last byte
  const uint8_t paper = inkIsZeroBit ? 0xFF : 0x00;                     // also turns a byte into its ink bits

  // Ink coverage of each cell, 0..255; pixels past the frame count as paper.
  for (int cy = 0; cy < ch; ++cy) {
    uint8_t* g = grid + static_cast<size_t>(cy) * cw;
    memset(g, 0, cw);
    const int yEnd = (cy + 1) * kCellPx < h ? (cy + 1) * kCellPx : h;
    for (int y = cy * kCellPx; y < yEnd; ++y) {
      const uint8_t* row = bits + static_cast<size_t>(y) * strideBytes;
      addRowInk(row, g, fullBytes, paper);
      if (tailBits) {
        const unsigned ink = (row[fullBytes] ^ paper) & tailMask;
        uint8_t* tail = g + 2 * fullBytes;
        tail[0] = static_cast<uint8_t>(tail[0] + kBits4[ink >> 4]);
        if (2 * fullBytes + 1 < cw) tail[1] = static_cast<uint8_t>(tail[1] + kBits4[ink & 15]);
      }
    }
    for (int cx = 0; cx < cw; ++cx) g[cx] = static_cast<uint8_t>((g[cx] * 255 + 8) >> 4);
  }

  for (int pass = 0; pass < 2; ++pass) {
    for (int cy = 0; cy < ch; ++cy) boxLine(grid + static_cast<size_t>(cy) * cw, cw, 1, line);
    for (int cx = 0; cx < cw; ++cx) boxLine(grid + cx, ch, cw, line);
  }
  const std::array<uint8_t, 256>& density = glass == Glass::Light ? kLightDensity : kDensity;
  for (size_t i = 0; i < static_cast<size_t>(cw) * ch; ++i) grid[i] = density[grid[i]];

  // Serpentine Floyd-Steinberg to one bit; every pixel was read above, so each row is rewritten from paper.
  const size_t errRow = static_cast<size_t>(w) + 2;
  memset(errScratch, 0, 2 * errRow * sizeof(int16_t));
  int16_t* cur = errScratch + 1;
  int16_t* nxt = errScratch + errRow + 1;
  for (int y = 0; y < h; ++y) {
    const int vy = 2 * y - 3;  // eighths of a cell from the centre of cell row 0
    int cy = vy < 0 ? 0 : vy >> 3;
    int fy = vy < 0 ? 0 : vy & 7;
    if (cy >= ch - 1) {
      cy = ch - 1;
      fy = 0;
    }
    const uint8_t* r0 = grid + static_cast<size_t>(cy) * cw;
    addTargetRow(cur, w, r0, fy ? r0 + cw : r0, fy, cw);
    uint8_t* row = bits + static_cast<size_t>(y) * strideBytes;
    memset(row, paper, fullBytes);
    if (tailBits) row[fullBytes] = static_cast<uint8_t>((row[fullBytes] & ~tailMask) | (paper & tailMask));
    if (y & 1) {
      ditherRow<-1>(row, cur, nxt, w);
    } else {
      ditherRow<1>(row, cur, nxt, w);
    }
    int16_t* done = cur;
    cur = nxt;
    nxt = done;
  }
}

bool frostScreen(const GfxRenderer& renderer, const Glass glass) {
  uint8_t* frame = renderer.getFrameBuffer();
  if (!frame) {
    LOG_ERR("FROST", "no framebuffer");
    return false;
  }
  const int w = renderer.getDisplayWidth();
  const int h = renderer.getDisplayHeight();
  // One block: the error rows first (int16_t, at the allocation's alignment), the cell grid after them.
  const size_t errBytes = errScratchCount(w) * sizeof(int16_t);
  const size_t bytes = errBytes + cellScratchBytes(w, h);
  HalMemory::PsramBuffer scratch = HalMemory::allocatePsram(bytes);
  if (!scratch) {
    LOG_ERR("FROST", "no PSRAM scratch (%u bytes)", static_cast<unsigned>(bytes));
    return false;
  }
  renderer.flattenUiInk();
  [[maybe_unused]] const uint32_t began = bobo::os::now_ms();
  frostBits(frame, w, h, renderer.getDisplayWidthBytes(), true, scratch.get() + errBytes,
            reinterpret_cast<int16_t*>(scratch.get()), glass);
  LOG_DBG("FROST", "%dx%d frosted in %u ms", w, h, static_cast<unsigned>(bobo::os::now_ms() - began));
  return true;
}

void copyRows(const GfxRenderer& renderer, const uint8_t* frame, int top, int bottom) {
  uint8_t* dst = renderer.getFrameBuffer();
  if (!dst || !frame) return;
  const int pw = renderer.getDisplayWidth(), ph = renderer.getDisplayHeight();
  const int stride = renderer.getDisplayWidthBytes();
  top = top < 0 ? 0 : top;
  // Screen rows are panel rows in landscape, panel columns in portrait (GfxRendererInternal.h rotateCoordinates).
  switch (renderer.getOrientation()) {
    case GfxRenderer::LandscapeCounterClockwise:
    case GfxRenderer::LandscapeClockwise: {
      bottom = bottom > ph ? ph : bottom;
      if (bottom <= top) return;
      const int y0 = renderer.getOrientation() == GfxRenderer::LandscapeClockwise ? ph - bottom : top;
      memcpy(dst + static_cast<size_t>(y0) * stride, frame + static_cast<size_t>(y0) * stride,
             static_cast<size_t>(bottom - top) * stride);
      return;
    }
    default: {
      bottom = bottom > pw ? pw : bottom;
      if (bottom <= top) return;
      const bool inverted = renderer.getOrientation() == GfxRenderer::PortraitInverted;
      const int c0 = inverted ? pw - bottom : top;  // panel columns [c0, c1)
      const int c1 = inverted ? pw - top : bottom;
      const int b0 = c0 >> 3, b1 = (c1 - 1) >> 3;
      const uint8_t m0 = static_cast<uint8_t>(0xFFu >> (c0 & 7));               // c0 .. the byte's end
      const uint8_t m1 = static_cast<uint8_t>(0xFF00u >> (((c1 - 1) & 7) + 1));  // the byte's start .. c1 - 1
      for (int y = 0; y < ph; ++y) {
        uint8_t* d = dst + static_cast<size_t>(y) * stride;
        const uint8_t* s = frame + static_cast<size_t>(y) * stride;
        if (b0 == b1) {
          const uint8_t m = m0 & m1;
          d[b0] = static_cast<uint8_t>((d[b0] & ~m) | (s[b0] & m));
          continue;
        }
        d[b0] = static_cast<uint8_t>((d[b0] & ~m0) | (s[b0] & m0));
        if (b1 > b0 + 1) memcpy(d + b0 + 1, s + b0 + 1, static_cast<size_t>(b1 - b0 - 1));
        d[b1] = static_cast<uint8_t>((d[b1] & ~m1) | (s[b1] & m1));
      }
      return;
    }
  }
}

}  // namespace ui::frost
