// Host test for the round shapes, the ink-mask blit and drawIconGray of
// lib/GfxRenderer/GfxRendererPrimitives.cpp. run_tests.py copies the production renderer
// sources verbatim next to small doubles for the display, logging and font cache, and this
// single translation unit draws into a real 1 bpp panel buffer in all four orientations.
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

// The test owns the panel buffer and calls the private fillArc, so it opens the class up.
#define private public
#include "GfxRenderer.h"
#undef private
#include "GfxRendererPrimitives.cpp"
#include "ScreenSize.inc"
#include "components/icons/appsOrbIcon.h"

void GfxRenderer::freeBwBufferChunks() {}

static unsigned allocations = 0;
void* operator new(std::size_t n) {
  ++allocations;
  if (void* p = std::malloc(n ? n : 1)) return p;
  std::abort();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

#define CHECK(cond, ...)                                            \
  do {                                                              \
    if (!(cond)) {                                                  \
      std::printf("FAIL %s:%d: %s\n  ", __FILE__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                                     \
      std::printf("\n");                                            \
      std::exit(1);                                                 \
    }                                                               \
  } while (0)

namespace {

constexpr GfxRenderer::Orientation kOrientations[] = {GfxRenderer::Portrait, GfxRenderer::LandscapeClockwise,
                                                      GfxRenderer::PortraitInverted,
                                                      GfxRenderer::LandscapeCounterClockwise};

struct Panel {
  HalDisplay display;
  std::vector<uint8_t> fb;
  GfxRenderer r;
  explicit Panel(const int w = 800, const int h = 480) : fb(static_cast<size_t>(w) * h / 8, 0xFF), r(display) {
    r.frameBuffer = fb.data();
    r.panelWidth = static_cast<uint16_t>(w);
    r.panelHeight = static_cast<uint16_t>(h);
    r.panelWidthBytes = static_cast<uint16_t>(w / 8);
    r.frameBufferSize = static_cast<uint32_t>(fb.size());
  }
  void clear(const bool black = false) { std::fill(fb.begin(), fb.end(), black ? 0x00 : 0xFF); }
  bool ink(const int x, const int y) const {
    int px = 0, py = 0;
    gfxInternal::rotateCoordinates(r.getOrientation(), x, y, &px, &py, r.panelWidth, r.panelHeight);
    return ((fb[py * r.panelWidthBytes + px / 8] >> (7 - px % 8)) & 1) == 0;
  }
};

// Logical pixels around a shape: local (0, 0) is the shape's top-left pixel.
struct Raster {
  int w = 0, h = 0, margin = 0;
  std::vector<uint8_t> px;
  bool at(const int x, const int y) const {
    const int gx = x + margin, gy = y + margin;
    return gx >= 0 && gy >= 0 && gx < w && gy < h && px[gy * w + gx];
  }
  bool operator==(const Raster& o) const { return w == o.w && h == o.h && px == o.px; }
};

constexpr int kMargin = 3;
constexpr int kOx = 41, kOy = 37;  // odd origin crosses framebuffer byte boundaries in every orientation

Raster grab(const Panel& p, const int w, const int h, const int ox = kOx, const int oy = kOy) {
  Raster out{w + 2 * kMargin, h + 2 * kMargin, kMargin, {}};
  out.px.resize(static_cast<size_t>(out.w) * out.h);
  for (int y = 0; y < out.h; ++y)
    for (int x = 0; x < out.w; ++x) out.px[y * out.w + x] = p.ink(ox - kMargin + x, oy - kMargin + y);
  return out;
}

Raster ideal(const int w, const int h, const std::function<bool(double, double)>& inside) {
  Raster out{w + 2 * kMargin, h + 2 * kMargin, kMargin, {}};
  out.px.resize(static_cast<size_t>(out.w) * out.h);
  for (int y = 0; y < out.h; ++y)
    for (int x = 0; x < out.w; ++x) out.px[y * out.w + x] = inside(x - kMargin + 0.5, y - kMargin + 0.5);
  return out;
}

void dump(const Raster& a, const Raster& b) {
  for (int y = 0; y < a.h; ++y) {
    for (int x = 0; x < a.w; ++x) std::printf("%c", a.px[y * a.w + x] ? '#' : '.');
    std::printf("   ");
    for (int x = 0; x < b.w; ++x) std::printf("%c", b.px[y * b.w + x] ? '#' : '.');
    std::printf("\n");
  }
}

void expectSame(const Raster& got, const Raster& want, const char* what, const int a, const int b, const int c,
                const int d = 0) {
  if (got == want) return;
  std::printf("got (left) vs expected (right):\n");
  dump(got, want);
  CHECK(false, "%s %d %d %d %d", what, a, b, c, d);
}

Raster mirrorX(const Raster& in) {
  Raster out = in;
  for (int y = 0; y < in.h; ++y)
    for (int x = 0; x < in.w; ++x) out.px[y * in.w + x] = in.px[y * in.w + (in.w - 1 - x)];
  return out;
}
Raster mirrorY(const Raster& in) {
  Raster out = in;
  for (int y = 0; y < in.h; ++y)
    for (int x = 0; x < in.w; ++x) out.px[y * in.w + x] = in.px[(in.h - 1 - y) * in.w + x];
  return out;
}
Raster transpose(const Raster& in) {
  Raster out{in.h, in.w, in.margin, std::vector<uint8_t>(in.px.size())};
  for (int y = 0; y < in.h; ++y)
    for (int x = 0; x < in.w; ++x) out.px[x * out.w + y] = in.px[y * in.w + x];
  return out;
}

// Nothing outside the shape's own w x h box.
void expectInBox(const Raster& r, const int w, const int h, const char* what) {
  for (int y = -kMargin; y < h + kMargin; ++y)
    for (int x = -kMargin; x < w + kMargin; ++x)
      if (x < 0 || y < 0 || x >= w || y >= h) CHECK(!r.at(x, y), "%s spills to (%d, %d) of %dx%d", what, x, y, w, h);
}

// Convex outline: every row and column is one run, run edges move monotonically toward the
// middle, and the extreme row/column is no single-pixel tip (at least half the next one).
void expectConvex(const Raster& r, const int w, const int h, const char* what) {
  for (int pass = 0; pass < 2; ++pass) {
    const Raster& g = pass == 0 ? r : transpose(r);
    const int rows = pass == 0 ? h : w, cols = pass == 0 ? w : h;
    std::vector<int> left, right;
    for (int y = 0; y < rows; ++y) {
      int first = -1, last = -1, runs = 0;
      for (int x = 0; x < cols; ++x) {
        if (g.at(x, y) && !g.at(x - 1, y)) ++runs;
        if (g.at(x, y)) {
          if (first < 0) first = x;
          last = x;
        }
      }
      CHECK(runs <= 1, "%s: %d runs on line %d (%dx%d)", what, runs, y, w, h);
      if (first >= 0) {
        left.push_back(first);
        right.push_back(last);
      }
    }
    const int n = static_cast<int>(left.size());
    for (int i = 1; i < n; ++i) {
      const bool upper = i <= n / 2;
      CHECK(upper ? left[i] <= left[i - 1] && right[i] >= right[i - 1]
                  : left[i] >= left[i - 1] && right[i] <= right[i - 1],
            "%s: outline not convex at line %d (%dx%d)", what, i, w, h);
    }
    if (n >= 2) {
      const int a = right[0] - left[0] + 1, b = right[1] - left[1] + 1;
      const int c = right[n - 1] - left[n - 1] + 1, d = right[n - 2] - left[n - 2] + 1;
      CHECK(2 * a >= b && 2 * c >= d, "%s: one-pixel tip %d/%d %d/%d (%dx%d)", what, a, b, c, d, w, h);
    }
  }
}

// Every changed pixel lies within one pixel of the old shape's edge.
int edgeOnlyDiff(const Raster& now, const Raster& old, const char* what, const int a, const int b, const int c) {
  int diffs = 0;
  for (int y = -kMargin; y < now.h - kMargin; ++y)
    for (int x = -kMargin; x < now.w - kMargin; ++x) {
      if (now.at(x, y) == old.at(x, y)) continue;
      ++diffs;
      bool edge = false;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) edge = edge || old.at(x + dx, y + dy) != old.at(x, y);
      if (!edge) {
        std::printf("new (left) vs legacy (right):\n");
        dump(now, old);
      }
      CHECK(edge, "%s %d %d %d: pixel (%d, %d) changed away from the old edge", what, a, b, c, x, y);
    }
  return diffs;
}

// Model of the shapes: pixel centers inside a box [0, w) x [0, h) with round corners.
double drawnRadius(const int w, const int h, const int radius, const bool fourCorners) {
  if (radius <= 0) return 0;
  const double limit = fourCorners ? std::min(w, h) / 2.0 : std::min(w, h);
  return 2.0 * radius + 1 >= 2 * limit ? limit : std::min<double>(radius, limit);
}

bool insideRounded(const double x, const double y, const double w, const double h, const double R, const bool tl,
                   const bool tr, const bool bl, const bool br) {
  if (x < 0 || y < 0 || x > w || y > h) return false;
  const auto outside = [&](const double cx, const double cy) {
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) > R * R;
  };
  if (tl && x < R && y < R && outside(R, R)) return false;
  if (tr && x > w - R && y < R && outside(w - R, R)) return false;
  if (bl && x < R && y > h - R && outside(R, h - R)) return false;
  if (br && x > w - R && y > h - R && outside(w - R, h - R)) return false;
  return true;
}

// The pre-pixel-center rounded rect, kept verbatim as the reference for edge-only diffs.
namespace legacy {
template <Color color>
void fillArc(const GfxRenderer& g, const int maxRadius, const int cx, const int cy, const int xDir, const int yDir) {
  if (maxRadius <= 0) return;
  const int radiusSq = maxRadius * maxRadius;
  int x = maxRadius;
  for (int dy = 0; dy <= maxRadius; ++dy) {
    while (x > 0 && (x * x + dy * dy) > radiusSq) --x;
    const int py = cy + yDir * dy;
    int x0 = cx;
    int x1 = cx + xDir * x;
    if (x0 > x1) std::swap(x0, x1);
    g.fillRectDither(x0, py, x1 - x0 + 1, 1, color);
  }
}

void fillRoundedRect(const GfxRenderer& g, const int x, const int y, const int width, const int height,
                     const int cornerRadius, bool roundTopLeft, bool roundTopRight, bool roundBottomLeft,
                     bool roundBottomRight, const Color color) {
  if (width <= 0 || height <= 0) return;
  const int roundedSides = (!roundTopLeft || !roundTopRight || !roundBottomLeft || !roundBottomRight) ? 1 : 2;
  const int maxRadius = std::min({cornerRadius, width / roundedSides, height / roundedSides});
  if (maxRadius <= 0) {
    g.fillRectDither(x, y, width, height, color);
    return;
  }
  const int horizontalWidth = width - 2 * maxRadius;
  if (horizontalWidth > 0) g.fillRectDither(x + maxRadius + 1, y, horizontalWidth - 2, height, color);
  const int leftFillTop = y + (roundTopLeft ? (maxRadius + 1) : 0);
  const int leftFillBottom = y + height - 1 - (roundBottomLeft ? (maxRadius + 1) : 0);
  if (leftFillBottom >= leftFillTop)
    g.fillRectDither(x, leftFillTop, maxRadius + 1, leftFillBottom - leftFillTop + 1, color);
  const int rightFillTop = y + (roundTopRight ? (maxRadius + 1) : 0);
  const int rightFillBottom = y + height - 1 - (roundBottomRight ? (maxRadius + 1) : 0);
  if (rightFillBottom >= rightFillTop)
    g.fillRectDither(x + width - maxRadius - 1, rightFillTop, maxRadius + 1, rightFillBottom - rightFillTop + 1, color);
  if (roundTopLeft) fillArc<Color::Black>(g, maxRadius, x + maxRadius, y + maxRadius, -1, -1);
  if (roundTopRight) fillArc<Color::Black>(g, maxRadius, x + width - maxRadius - 1, y + maxRadius, 1, -1);
  if (roundBottomRight)
    fillArc<Color::Black>(g, maxRadius, x + width - maxRadius - 1, y + height - maxRadius - 1, 1, 1);
  if (roundBottomLeft) fillArc<Color::Black>(g, maxRadius, x + maxRadius, y + height - maxRadius - 1, -1, 1);
}

void drawArc(const GfxRenderer& g, const int maxRadius, const int cx, const int cy, const int xDir, const int yDir,
             const int lineWidth, const bool state) {
  const int stroke = std::min(lineWidth, maxRadius);
  const int innerRadius = std::max(maxRadius - stroke, 0);
  const int outerRadius = maxRadius;
  if (outerRadius <= 0) return;
  const int outerRadiusSq = outerRadius * outerRadius;
  const int innerRadiusSq = innerRadius * innerRadius;
  int xOuter = outerRadius;
  int xInner = innerRadius;
  for (int dy = 0; dy <= outerRadius; ++dy) {
    while (xOuter > 0 && (xOuter * xOuter + dy * dy) > outerRadiusSq) --xOuter;
    while (xInner > 0 && ((xInner - 1) * (xInner - 1) + dy * dy) >= innerRadiusSq) --xInner;
    if (xOuter < xInner) continue;
    const int x0 = cx + xDir * xInner;
    const int x1 = cx + xDir * xOuter;
    g.fillRect(std::min(x0, x1), cy + yDir * dy, std::abs(x1 - x0) + 1, 1, state);
  }
}

void drawRoundedRect(const GfxRenderer& g, const int x, const int y, const int width, const int height,
                     const int lineWidth, const int cornerRadius, bool roundTopLeft, bool roundTopRight,
                     bool roundBottomLeft, bool roundBottomRight, bool state) {
  if (lineWidth <= 0 || width <= 0 || height <= 0) return;
  const int maxRadius = std::min({cornerRadius, width / 2, height / 2});
  if (maxRadius <= 0) {
    g.drawRect(x, y, width, height, lineWidth, state);
    return;
  }
  const int stroke = std::min(lineWidth, maxRadius);
  const int right = x + width - 1;
  const int bottom = y + height - 1;
  const int horizontalWidth = width - 2 * maxRadius;
  if (horizontalWidth > 0) {
    if (roundTopLeft || roundTopRight) g.fillRect(x + maxRadius, y, horizontalWidth, stroke, state);
    if (roundBottomLeft || roundBottomRight)
      g.fillRect(x + maxRadius, bottom - stroke + 1, horizontalWidth, stroke, state);
  }
  const int verticalHeight = height - 2 * maxRadius;
  if (verticalHeight > 0) {
    if (roundTopLeft || roundBottomLeft) g.fillRect(x, y + maxRadius, stroke, verticalHeight, state);
    if (roundTopRight || roundBottomRight) g.fillRect(right - stroke + 1, y + maxRadius, stroke, verticalHeight, state);
  }
  if (roundTopLeft) drawArc(g, maxRadius, x + maxRadius, y + maxRadius, -1, -1, lineWidth, state);
  if (roundTopRight) drawArc(g, maxRadius, right - maxRadius, y + maxRadius, 1, -1, lineWidth, state);
  if (roundBottomRight) drawArc(g, maxRadius, right - maxRadius, bottom - maxRadius, 1, 1, lineWidth, state);
  if (roundBottomLeft) drawArc(g, maxRadius, x + maxRadius, bottom - maxRadius, -1, 1, lineWidth, state);
}
}  // namespace legacy

struct Corners {
  bool tl, tr, bl, br;
  bool all() const { return tl && tr && bl && br; }
};
constexpr Corners kAll{true, true, true, true};

unsigned legacyDiffs = 0, legacyCases = 0;

void fillShapes() {
  Panel p;
  unsigned shapes = 0;
  const auto check = [&](const int w, const int h, const int radius, const Corners c) {
    p.clear();
    const unsigned before = allocations;
    p.r.fillRoundedRect(kOx, kOy, w, h, radius, c.tl, c.tr, c.bl, c.br, Color::Black);
    CHECK(allocations == before, "fillRoundedRect allocated");
    const Raster got = grab(p, w, h);
    const double R = drawnRadius(w, h, radius, c.all());
    expectSame(got,
               ideal(w, h, [&](double x, double y) { return insideRounded(x, y, w, h, R, c.tl, c.tr, c.bl, c.br); }),
               "fillRoundedRect w h r corners", w, h, radius, c.tl * 8 + c.tr * 4 + c.bl * 2 + c.br);
    expectInBox(got, w, h, "fillRoundedRect");
    if (c.all()) {
      expectConvex(got, w, h, "fillRoundedRect");
      CHECK(got == mirrorX(got) && got == mirrorY(got), "fill %dx%d r%d not mirror symmetric", w, h, radius);
      if (w == h) CHECK(got == transpose(got), "fill %dx%d r%d not diagonal symmetric", w, h, radius);
    }
    // The legacy code overlapped its arcs once partial corners exceeded half a side.
    if (c.all() || 2 * radius <= std::min(w, h)) {
      p.clear();
      legacy::fillRoundedRect(p.r, kOx, kOy, w, h, radius, c.tl, c.tr, c.bl, c.br, Color::Black);
      legacyDiffs += edgeOnlyDiff(got, grab(p, w, h), "fill vs legacy", w, h, radius);
      ++legacyCases;
    }
    ++shapes;
  };
  for (int d = 1; d <= 110; ++d) check(d, d, d / 2, kAll);
  for (int w : {1, 2, 3, 5, 8, 13, 21, 34, 55, 89})
    for (int h : {1, 2, 3, 5, 8, 13, 21, 34, 55})
      for (int r : {0, 1, 2, 3, 4, 6, 10, 17, 30, std::min(w, h) / 2, 1000}) check(w, h, r, kAll);
  // Partial corners (AI panel, Lyra hints): unrounded corners stay square.
  for (int mask = 0; mask < 16; ++mask) {
    const Corners c{(mask & 8) != 0, (mask & 4) != 0, (mask & 2) != 0, (mask & 1) != 0};
    for (const auto& [w, h, r] : {std::array{30, 20, 6}, std::array{21, 13, 20}, std::array{9, 9, 4},
                                  std::array{80, 40, 12}, std::array{7, 30, 3}})
      check(w, h, r, c);
  }
  std::printf(
      "fillRoundedRect: %u shapes match the pixel-center model; circles 1..110 px and rects mirror/diagonal "
      "symmetric, convex, inside their box\n",
      shapes);
}

void strokeShapes() {
  Panel p;
  unsigned shapes = 0;
  const auto check = [&](const int w, const int h, const int radius, const int line) {
    p.clear();
    const unsigned before = allocations;
    p.r.drawRoundedRect(kOx, kOy, w, h, line, radius, true);
    CHECK(allocations == before, "drawRoundedRect allocated");
    const Raster got = grab(p, w, h);
    const double R = drawnRadius(w, h, radius, true);
    const int s = std::min(line, (std::min(w, h) + 1) / 2);
    const int iw = w - 2 * s, ih = h - 2 * s;
    const double ir = std::max(R - s, 0.0);
    expectSame(got,
               ideal(w, h,
                     [&](double x, double y) {
                       const bool hole =
                           iw > 0 && ih > 0 && insideRounded(x - s, y - s, iw, ih, ir, true, true, true, true);
                       return insideRounded(x, y, w, h, R, true, true, true, true) && !hole;
                     }),
               "drawRoundedRect w h r line", w, h, radius, line);
    expectInBox(got, w, h, "drawRoundedRect");
    CHECK(got == mirrorX(got) && got == mirrorY(got), "stroke %dx%d r%d s%d not mirror symmetric", w, h, radius, line);
    if (w == h) CHECK(got == transpose(got), "stroke %dx%d r%d s%d not diagonal symmetric", w, h, radius, line);
    // Straight sides are exactly the stroke thick.
    if (iw > 0 && ih > 0 && h > 2 * R + 1) {
      int run = 0;
      while (got.at(run, h / 2)) ++run;
      CHECK(run == s, "side %d px, stroke %d (%dx%d r%d)", run, s, w, h, radius);
    }
    if (iw > 0 && ih > 0 && w > 2 * R + 1) {
      int run = 0;
      while (got.at(w / 2, run)) ++run;
      CHECK(run == s, "top %d px, stroke %d (%dx%d r%d)", run, s, w, h, radius);
    }
    // The inner corner is round, not a right angle, once the radius clears the stroke by 2 px.
    if (iw > 2 && ih > 2 && R - s >= 2 && insideRounded(s + 0.5, s + 0.5, w, h, R, true, true, true, true))
      CHECK(got.at(s, s), "square inner corner %dx%d r%d s%d", w, h, radius, line);
    // The legacy code filled the whole corner once the stroke reached the radius, and its offset
    // arcs closed holes of 2 px or less; compare real rings only.
    if (line < std::min({radius, w / 2, h / 2}) && w - 2 * line > 2 && h - 2 * line > 2) {
      p.clear();
      legacy::drawRoundedRect(p.r, kOx, kOy, w, h, line, radius, true, true, true, true, true);
      legacyDiffs += edgeOnlyDiff(got, grab(p, w, h), "stroke vs legacy", w, h, radius);
      ++legacyCases;
    }
    ++shapes;
  };
  for (int d = 2; d <= 110; ++d)
    for (int s : {1, 2, 3, 4}) check(d, d, d / 2, s);
  for (int w : {4, 5, 8, 13, 21, 34, 55, 89})
    for (int h : {4, 5, 8, 13, 21, 34, 55})
      for (int r : {1, 2, 3, 4, 5, 6, 8, 10, 17, 30, std::min(w, h) / 2})
        for (int s : {1, 2, 3, 4, 5}) check(w, h, r, s);

  // Partial corners keep their open sides: Lyra hint tabs (bottom open) and side tabs.
  for (const Corners c :
       {Corners{true, true, false, false}, Corners{false, true, false, true}, Corners{true, false, true, false}}) {
    for (const auto& [w, h, r, s] : {std::array{80, 40, 6, 1}, std::array{48, 78, 8, 2}, std::array{30, 30, 10, 3}}) {
      p.clear();
      p.r.drawRoundedRect(kOx, kOy, w, h, s, r, c.tl, c.tr, c.bl, c.br, true);
      const Raster got = grab(p, w, h);
      expectInBox(got, w, h, "partial drawRoundedRect");
      const int corner = r;  // radius below half the short side: drawn as given
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
          const bool left = x < corner, right = x >= w - corner, top = y < corner, bottom = y >= h - corner;
          if ((left && top && !c.tl) || (right && top && !c.tr) || (left && bottom && !c.bl) ||
              (right && bottom && !c.br))
            CHECK(!got.at(x, y), "open corner inked at (%d, %d)", x, y);
        }
      if (!c.bl && !c.br)
        for (int x = 0; x < w; ++x) CHECK(!got.at(x, h - 1), "open bottom side inked");
      if (!c.tl && !c.bl)
        for (int y = 0; y < h; ++y) CHECK(!got.at(0, y), "open left side inked");
      p.clear();
      p.r.drawRoundedRect(kOx, kOy, w, h, s, r, c.tr, c.tl, c.br, c.bl, true);
      CHECK(grab(p, w, h) == mirrorX(got), "partial corners are not mirror images");
      p.clear();
      legacy::drawRoundedRect(p.r, kOx, kOy, w, h, s, r, c.tl, c.tr, c.bl, c.br, true);
      legacyDiffs += edgeOnlyDiff(got, grab(p, w, h), "partial stroke vs legacy", w, h, r);
      ++legacyCases;
      ++shapes;
    }
  }
  std::printf(
      "drawRoundedRect: %u shapes match outer-minus-concentric-inner; sides exactly the stroke, round inner "
      "corners, open sides of partial corners kept\n",
      shapes);
}

void arcs() {
  Panel p;
  unsigned arcsChecked = 0;
  const int cx = 200, cy = 150;
  for (int radius = 1; radius <= 40; ++radius)
    for (const auto& [xd, yd] : {std::pair{1, 1}, std::pair{-1, 1}, std::pair{1, -1}, std::pair{-1, -1}})
      for (int line = 0; line <= 6; ++line) {
        p.clear();
        if (line == 0)
          p.r.fillArc<Color::Black>(radius, cx, cy, xd, yd);
        else
          p.r.drawArc(radius, cx, cy, xd, yd, line, true);
        const int outer = 2 * radius + 1, hole = 2 * (radius - line) + 1;
        for (int j = -2; j <= radius + 2; ++j)
          for (int i = -2; i <= radius + 2; ++i) {
            const int d = 4 * (i * i + j * j);
            const bool want = i >= 0 && j >= 0 && d < outer * outer && (line == 0 || hole <= 0 || d > hole * hole);
            CHECK(p.ink(cx + xd * i, cy + yd * j) == want, "arc r%d line%d dir(%d,%d) at (%d, %d)", radius, line, xd,
                  yd, i, j);
            // Quarter is symmetric about its diagonal.
            CHECK(p.ink(cx + xd * i, cy + yd * j) == p.ink(cx + xd * j, cy + yd * i), "arc not diagonal symmetric");
          }
        // Axes keep radius + 1 pixels; a stroke is exactly lineWidth thick along them.
        int axis = 0;
        for (int i = 0; i <= radius; ++i) axis += p.ink(cx + xd * i, cy);
        CHECK(axis == (line == 0 ? radius + 1 : std::min(line, radius + 1)), "arc axis %d r%d line%d", axis, radius,
              line);
        ++arcsChecked;
      }
  std::printf("fillArc/drawArc: %u quarters by pixel centers, diagonal symmetric, axes radius + 1 px, stroke exact\n",
              arcsChecked);
}

// Asymmetric 13 x 7 pattern; bit 1 = ink.
constexpr int kMaskW = 13, kMaskH = 7;
constexpr uint8_t kMask[] = {0b10000000, 0b00001000, 0b11000000, 0b00011000, 0b10100000, 0b00000000, 0b11111111,
                             0b11111000, 0b00000000, 0b00000000, 0b01010101, 0b01010000, 0b10000000, 0b00000000};
bool maskBit(const int x, const int y) { return (kMask[y * 2 + x / 8] >> (7 - x % 8)) & 1; }

// 8 x 8 icon, 2 bpp, levels cycling 0..3 with an asymmetric offset.
uint8_t kIcon[16];
int iconLevel(const int x, const int y) { return (x + 2 * y + (x > 5)) & 3; }

void blits() {
  for (int x = 0; x < 8; ++x)
    for (int y = 0; y < 8; ++y) kIcon[y * 2 + x / 4] |= static_cast<uint8_t>(iconLevel(x, y) << (6 - (x % 4) * 2));
  unsigned checks = 0;
  for (const auto o : kOrientations) {
    Panel p;
    p.r.setOrientation(o);
    for (const bool black : {false, true}) {
      p.clear(black);
      const unsigned before = allocations;
      p.r.drawInkMask(kMask, kOx, kOy, kMaskW, kMaskH);
      p.r.drawIconGray(kIcon, kOx + 20, kOy, 8);
      CHECK(allocations == before, "blit allocated");
      for (int y = -2; y < kMaskH + 2; ++y)
        for (int x = -2; x < kMaskW + 2; ++x) {
          const bool bit = x >= 0 && y >= 0 && x < kMaskW && y < kMaskH && maskBit(x, y);
          // 0 bits and pixels around the mask keep the background.
          CHECK(p.ink(kOx + x, kOy + y) == (bit || black), "ink mask orientation %d at (%d, %d)", o, x, y);
          ++checks;
        }
      for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
          // Dark gray and ink are black; paper and light gray keep the background.
          CHECK(p.ink(kOx + 20 + x, kOy + y) == (iconLevel(x, y) >= 2 || black), "icon level %d orientation %d",
                iconLevel(x, y), o);
          ++checks;
        }
    }
    // Clipped at the screen edge without touching anything else.
    p.clear();
    p.r.drawInkMask(kMask, -5, 3, kMaskW, kMaskH);
    for (int y = 0; y < kMaskH; ++y)
      for (int x = 0; x < kMaskW - 5; ++x) CHECK(p.ink(x, 3 + y) == maskBit(x + 5, y), "clipped mask");
  }
  std::printf(
      "drawInkMask/drawIconGray: %u pixel checks over 4 orientations; 0 bits and levels 0-1 untouched, "
      "levels 2-3 black, clipped at the edge\n",
      checks);
}

void orientations() {
  Raster first;
  for (const auto o : kOrientations) {
    Panel p;
    p.r.setOrientation(o);
    p.r.fillRoundedRect(kOx, kOy, 37, 23, 9, Color::Black);
    p.r.drawRoundedRect(kOx + 2, kOy + 2, 33, 19, 2, 7, false);
    p.r.fillRoundedRect(kOx + 40, kOy, 21, 21, 10, Color::DarkGray);
    p.r.drawRoundedRect(kOx + 64, kOy + 1, 11, 21, 1, 5, true, false, true, false, true);
    const Raster now = grab(p, 80, 24);
    if (o == GfxRenderer::Portrait) first = now;
    CHECK(now == first, "orientation %d draws a different logical image", o);
  }
  std::printf("orientations: identical logical pixels for fills, strokes, gray fills and partial corners\n");
}

// The pre-rendered Apps orb on its white footprint, as MainTabBarHelper::drawAppsOrb draws it.
void appsOrb() {
  namespace orb = apps_orb_icon;
  for (const bool active : {false, true}) {
    const int footprint = orb::kDiameter + 2 * (orb::kHalo + (active ? orb::kActiveGap : 0));
    const int size = active ? orb::kActiveSize : orb::kBallSize;
    const uint8_t* mask = active ? orb::kActiveInk : orb::kBallInk;
    const int cx = 120, cy = 140;  // orb rect starts at cx - kDiameter / 2
    Raster first;
    for (const auto o : kOrientations) {
      Raster planes[2];
      for (const bool black : {false, true}) {
        Panel p(orb::kDiameter > 80 ? 1216 : 800, orb::kDiameter > 80 ? 684 : 480);
        p.r.setOrientation(o);
        p.clear(black);
        const unsigned before = allocations;
        p.r.fillRoundedRect(cx - footprint / 2, cy - footprint / 2, footprint, footprint, footprint / 2, Color::White);
        p.r.drawInkMask(mask, cx - size / 2, cy - size / 2, size, size);
        CHECK(allocations == before, "orb allocated");
        planes[black] = grab(p, footprint, footprint, cx - footprint / 2, cy - footprint / 2);
      }
      for (int y = -kMargin; y < footprint + kMargin; ++y)
        for (int x = -kMargin; x < footprint + kMargin; ++x) {
          // MainTabBarHelper::tabAt: pixel centers within the footprint's diameter.
          const int dx = 2 * x + 1 - footprint, dy = 2 * y + 1 - footprint;
          const bool touch = dx * dx + dy * dy <= footprint * footprint;
          const int mx = x - (footprint - size) / 2, my = y - (footprint - size) / 2;
          const bool bit = mx >= 0 && my >= 0 && mx < size && my < size &&
                           ((mask[my * ((size + 7) / 8) + mx / 8] >> (7 - mx % 8)) & 1);
          if (touch) {
            CHECK(planes[0].at(x, y) == bit && planes[1].at(x, y) == bit, "orb pixel (%d, %d) active %d", x, y, active);
          } else {
            CHECK(!planes[0].at(x, y) && planes[1].at(x, y), "orb paints outside its touch circle at (%d, %d)", x, y);
          }
        }
      if (o == GfxRenderer::Portrait) first = planes[0];
      CHECK(planes[0] == first, "orb differs in orientation %d", o);
    }
  }
  std::printf(
      "%s apps orb: footprint == touch circle, mask ink inside it, same pixels in 4 orientations, "
      "no allocations\n",
      orb::kDiameter > 80 ? "S31" : "S3");
}

}  // namespace

// "orb" runs only the density-specific orb check; anything else runs everything.
int main(int argc, char** argv) {
  if (argc < 2 || std::strcmp(argv[1], "orb") != 0) {
    fillShapes();
    strokeShapes();
    std::printf("legacy comparison: %u shapes, %u changed pixels, all within 1 px of the old edge\n", legacyCases,
                legacyDiffs);
    arcs();
    blits();
    orientations();
  }
  appsOrb();
  return 0;
}
