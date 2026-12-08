#include "BoBoBrand.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>

namespace BoBoBrand {
namespace {
// --- The brand's geometry (docs/brand.md), in units of a cap height of 100 ---
constexpr float kCap = 100;
constexpr float kStem = 26;         // the B's vertical stroke
constexpr float kBar = 20;          // its horizontal strokes and the bowls' outer side
constexpr float kBWidth = 74;
constexpr float kBowl = 60;         // each bowl's height: the two overlap on the middle bar
constexpr float kO = 72;            // the o's diameter (the x-height)
constexpr float kOCounter = 26;     // its counter's diameter
constexpr float kLetterGap = 6;
constexpr float kCapsuleW = 36;     // the capsule key, as tall as the B
constexpr float kCapsuleGap = 14;   // capsule to B
constexpr float kSeam = 4;          // between the capsule's halves
constexpr float kCapsuleLine = 6;   // its bottom half's outline
constexpr float kLockupW = kCapsuleW + kCapsuleGap + 2 * (kBWidth + kLetterGap + kO) + kLetterGap;  // 360
constexpr int kTileRadiusPct = 22;  // the square mark's corner, % of its size
constexpr float kTileFill = 0.5f;   // the capsule and B's height in the mark, of its size

// Units to pixels from an origin; every edge is rounded on its own, so shapes
// that meet in units meet in pixels.
struct Grid {
  int x;
  int y;
  float s;
  int X(const float u) const { return x + static_cast<int>(lroundf(u * s)); }
  int Y(const float u) const { return y + static_cast<int>(lroundf(u * s)); }
};

void box(const GfxRenderer& r, const Grid& g, const float x0, const float y0, const float x1, const float y1,
         const bool black) {
  const int px = g.X(x0);
  const int py = g.Y(y0);
  const int w = g.X(x1) - px;
  const int h = g.Y(y1) - py;
  if (w > 0 && h > 0) r.fillRect(px, py, w, h, black);
}

// A disc by scanlines, sampled at pixel centres: exact at any size.
void disc(const GfxRenderer& r, const Grid& g, const float cx, const float cy, const float rad, const bool black) {
  const float pcx = g.x + cx * g.s;
  const float pcy = g.y + cy * g.s;
  const float pr = rad * g.s;
  for (int py = static_cast<int>(floorf(pcy - pr)); py <= static_cast<int>(ceilf(pcy + pr)); ++py) {
    const float dy = py + 0.5f - pcy;
    if (fabsf(dy) >= pr) continue;
    const float half = sqrtf(pr * pr - dy * dy);
    const int x0 = static_cast<int>(lroundf(pcx - half));
    const int x1 = static_cast<int>(lroundf(pcx + half));
    if (x1 > x0) r.fillRect(x0, py, x1 - x0, 1, black);
  }
}

// A "D": the rect up to the disc's centre and the half-disc beyond it.
void dShape(const GfxRenderer& r, const Grid& g, const float x0, const float y0, const float x1, const float y1,
            const bool black) {
  const float rad = (y1 - y0) / 2;
  box(r, g, x0, y0, x1 - rad, y1, black);
  disc(r, g, x1 - rad, y0 + rad, rad, black);
}

// B: two equal bowls overlapping on the middle bar, their left side the stem;
// the counters are concentric with the bowls, so every outer side is kBar thick.
void letterB(const GfxRenderer& r, const Grid& g, const float x, const bool black) {
  dShape(r, g, x, 0, x + kBWidth, kBowl, black);
  dShape(r, g, x, kCap - kBowl, x + kBWidth, kCap, black);
  dShape(r, g, x + kStem, kBar, x + kBWidth - kBar, kCap / 2 - kBar / 2, !black);
  dShape(r, g, x + kStem, kCap / 2 + kBar / 2, x + kBWidth - kBar, kCap - kBar, !black);
}

void letterO(const GfxRenderer& r, const Grid& g, const float x, const bool black) {
  disc(r, g, x + kO / 2, kCap - kO / 2, kO / 2, black);
  disc(r, g, x + kO / 2, kCap - kO / 2, kOCounter / 2, !black);
}

// Rows [from, to) of an upright stadium over the columns [left, left + width) and the rows
// [top, bottom), its ends half-discs of radius width / 2, sampled at pixel centres. Each row runs
// from its left end to that end's mirror image, so the shape is exactly symmetric however the
// float rounding falls.
void stadiumRows(const GfxRenderer& r, const int left, const int width, const int top, const int bottom,
                 const int from, const int to, const bool black) {
  if (width <= 0 || bottom <= top) return;
  const float rad = width / 2.0f;
  const float cx = left + rad;
  const float upper = top + rad;     // the top half-disc's centre
  const float lower = bottom - rad;  // the bottom one's
  for (int py = std::max(from, top); py < std::min(to, bottom); ++py) {
    const float yc = py + 0.5f;
    const float dy = yc < upper ? upper - yc : yc > lower ? yc - lower : 0.0f;
    if (dy >= rad) continue;
    const float half = sqrtf(rad * rad - dy * dy);
    const int x0 = std::max(left, static_cast<int>(ceilf(cx - half - 0.5f)));
    const int span = 2 * left + width - 2 * x0;  // x0 to its mirror image, inclusive
    if (span > 0) r.fillRect(x0, py, span, 1, black);
  }
}

// The capsule key: its top half solid, its bottom half an outline, a seam between. Snapped to
// whole pixels first (width, outline, seam), so the outline is equally thick on both sides and
// round the bottom at any size.
void capsule(const GfxRenderer& r, const Grid& g, const float x, const bool black) {
  const int left = g.X(x);
  const int width = g.X(x + kCapsuleW) - left;
  const int top = g.Y(0);
  const int bottom = g.Y(kCap);
  const int line = std::max(1, static_cast<int>(lroundf(kCapsuleLine * g.s)));
  const int seam = std::max(1, static_cast<int>(lroundf(kSeam * g.s)));
  const int topEnd = top + (bottom - top - seam) / 2;
  const int lowTop = topEnd + seam;
  stadiumRows(r, left, width, top, bottom, top, topEnd, black);
  stadiumRows(r, left, width, top, bottom, lowTop, bottom, black);
  // The bottom half's inside: the same stadium inset by the outline, so its arc is concentric.
  stadiumRows(r, left + line, width - 2 * line, top + line, bottom - line, lowTop + line, bottom - line, !black);
}
}  // namespace

int lockupWidth(const int height) { return static_cast<int>(lroundf(kLockupW * height / kCap)); }

void drawLockup(GfxRenderer& renderer, const int x, const int y, const int height) {
  const Grid g{x, y, height / kCap};
  float at = 0;
  capsule(renderer, g, at, true);
  at += kCapsuleW + kCapsuleGap;
  letterB(renderer, g, at, true);
  at += kBWidth + kLetterGap;
  letterO(renderer, g, at, true);
  at += kO + kLetterGap;
  letterB(renderer, g, at, true);
  at += kBWidth + kLetterGap;
  letterO(renderer, g, at, true);
}

void drawLogo(GfxRenderer& renderer, int x, int y, int size) {
  renderer.fillRoundedRect(x, y, size, size, size * kTileRadiusPct / 100, Color::Black);
  const float s = size * kTileFill / kCap;
  const float pairW = (kCapsuleW + kCapsuleGap + kBWidth) * s;
  const Grid g{x + static_cast<int>(lroundf((size - pairW) / 2)), y + static_cast<int>(lroundf((size - kCap * s) / 2)),
               s};
  capsule(renderer, g, 0, false);
  letterB(renderer, g, kCapsuleW + kCapsuleGap, false);
}

}  // namespace BoBoBrand
