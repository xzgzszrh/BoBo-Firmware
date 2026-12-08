// Host test for poster::fillPlacement (the 画报 lock screen, SleepActivity::renderBitmapSleepScreen):
// every placement must leave no blank pixel on the S3 (480x800) or the Plus (684x1216), keep the
// poster's shape and centre it. From the repository root: sh test/poster_fill/run.sh
#include "poster/PosterFill.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

int failures = 0;
void expect(const bool ok, const char* what, const int line, const int bw, const int bh, const int sw, const int sh) {
  if (!ok) {
    if (failures < 20) std::printf("FAIL line %d (%dx%d on %dx%d): %s\n", line, bw, bh, sw, sh, what);
    ++failures;
  }
}
#define EXPECT(cond) expect((cond), #cond, __LINE__, bw, bh, sw, sh)

struct Span {
  int x0, y0, x1, y1;  // inked screen area, exclusive end
};

// GfxRenderer::drawBitmap's 2-bit path (no crop) in its float arithmetic: pixel i at
// floor(i * scale) + offset, scaled only when the fit is below 1; a bound of 0 is none.
Span drawBitmapSpan(const int bw, const int bh, const int x, const int y, const int maxW, const int maxH) {
  float fit = 1.0f;
  bool bounded = false;
  if (maxW > 0) {
    fit = static_cast<float>(maxW) / static_cast<float>(bw);
    bounded = true;
  }
  if (maxH > 0) {
    const float h = static_cast<float>(maxH) / static_cast<float>(bh);
    fit = bounded ? std::min(fit, h) : h;
    bounded = true;
  }
  const bool scaled = bounded && fit < 1.0f;
  const int w = scaled ? static_cast<int>(std::floor((bw - 1) * fit)) + 1 : bw;
  const int h = scaled ? static_cast<int>(std::floor((bh - 1) * fit)) + 1 : bh;
  return {x, y, x + w, y + h};
}

// drawBitmap1Bit: the same mapping, its scale from the bounds the bitmap exceeds.
Span drawBitmap1BitSpan(const int bw, const int bh, const int x, const int y, const int maxW, const int maxH) {
  float scale = 1.0f;
  bool scaled = false;
  if (maxW > 0 && bw > maxW) {
    scale = static_cast<float>(maxW) / static_cast<float>(bw);
    scaled = true;
  }
  if (maxH > 0 && bh > maxH) {
    scale = std::min(scale, static_cast<float>(maxH) / static_cast<float>(bh));
    scaled = true;
  }
  const int w = scaled ? static_cast<int>(std::floor((bw - 1) * scale)) + 1 : bw;
  const int h = scaled ? static_cast<int>(std::floor((bh - 1) * scale)) + 1 : bh;
  return {x, y, x + w, y + h};
}

void covers(const Span s, const int bw, const int bh, const int sw, const int sh) {
  // No blank pixel anywhere on the screen, and the overflow split evenly (centred to a pixel or two).
  EXPECT(s.x0 <= 0 && s.y0 <= 0 && s.x1 >= sw && s.y1 >= sh);
  EXPECT(std::abs(-s.x0 - (s.x1 - sw)) <= 2 && std::abs(-s.y0 - (s.y1 - sh)) <= 2);
}

void check(const int bw, const int bh, const int sw, const int sh) {
  const auto f = poster::fillPlacement(bw, bh, sw, sh);
  if (f.upscale) {
    EXPECT(bw < sw || bh < sh);
    // drawBitmapUpscaled refuses a target smaller than the source.
    EXPECT(f.width >= bw && f.height >= bh);
    // A cover: one side exactly the screen's; the shape kept to within one target pixel.
    EXPECT(f.width == sw || f.height == sh);
    EXPECT(std::llabs(static_cast<int64_t>(f.width) * bh - static_cast<int64_t>(f.height) * bw) <= std::max(bw, bh));
    // drawBitmapUpscaled: source pixel i spans [x + i * W / n, x + (i + 1) * W / n).
    covers({f.x, f.y, f.x + f.width, f.y + f.height}, bw, bh, sw, sh);
  } else {
    EXPECT(bw >= sw && bh >= sh);
    // Bounded on exactly one side, at the screen's size.
    EXPECT((f.width == sw && f.height == 0) || (f.width == 0 && f.height == sh));
    const Span two = drawBitmapSpan(bw, bh, f.x, f.y, f.width, f.height);
    const Span one = drawBitmap1BitSpan(bw, bh, f.x, f.y, f.width, f.height);
    covers(two, bw, bh, sw, sh);
    covers(one, bw, bh, sw, sh);
    // The bound side ends exactly at the screen's edges (nothing cut from it).
    EXPECT(f.width ? (two.x0 == 0 && two.x1 == sw) : (two.y0 == 0 && two.y1 == sh));
  }
}

}  // namespace

int main() {
  constexpr int kScreens[][2] = {{480, 800}, {684, 1216}};
  constexpr int kPosters[][2] = {{480, 800},   {684, 1216},  {240, 400},  {600, 400}, {300, 300},
                                 {1000, 1500}, {1500, 1000}, {480, 1300}, {700, 600}, {1, 1}};
  for (const auto& s : kScreens) {
    for (const auto& p : kPosters) check(p[0], p[1], s[0], s[1]);
    // A sweep across sizes and shapes, smaller and larger than each screen.
    for (int w = 100; w <= 2048; w += 37)
      for (int h = 120; h <= 3072; h += 53) check(w, h, s[0], s[1]);
    for (int d = 0; d <= 4; ++d) {  // just around the screen's own size
      check(s[0] + d, s[1], s[0], s[1]);
      check(s[0], s[1] + d, s[0], s[1]);
      check(s[0] + d, s[1] + d, s[0], s[1]);
    }
  }

  // The reported case: an S3-size poster on the Plus used to sit 1:1 at (102, 208) with white margins
  // (calculateBitmapPlacement never enlarges); now 730 x 1216, centred, about 23 px cut on each side.
  {
    const int bw = 480, bh = 800, sw = 684, sh = 1216;
    const auto f = poster::fillPlacement(bw, bh, sw, sh);
    EXPECT(f.upscale && f.height == 1216 && f.width == 730 && f.x == -23 && f.y == 0);
  }
  // Exactly the screen's size: drawn as it is, unscaled, at the origin.
  for (const auto& s : kScreens) {
    const int bw = s[0], bh = s[1], sw = s[0], sh = s[1];
    const auto f = poster::fillPlacement(bw, bh, sw, sh);
    EXPECT(!f.upscale && f.x == 0 && f.y == 0);
    const Span two = drawBitmapSpan(bw, bh, f.x, f.y, f.width, f.height);
    EXPECT(two.x0 == 0 && two.y0 == 0 && two.x1 == sw && two.y1 == sh);
  }
  // Nothing to draw.
  {
    const int bw = 0, bh = 800, sw = 480, sh = 800;
    const auto f = poster::fillPlacement(bw, bh, sw, sh);
    EXPECT(!f.upscale && f.width == 0 && f.height == 0);
  }
  if (failures) {
    std::printf("poster_fill: %d failure(s)\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("poster_fill: PASS\n");
  return EXIT_SUCCESS;
}
