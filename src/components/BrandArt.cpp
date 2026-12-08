#include "BrandArt.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "components/AiKeyAnchor.h"
#include "components/BoBoBrand.h"
#include "components/UiChrome.h"
#include "fontIds.h"

namespace brand {
namespace {

constexpr float kPi = 3.14159265f;
constexpr float kNone = 1e9f;

int ir(const float v) { return static_cast<int>(lroundf(v)); }

// The rows of a stadium (a capsule; a disc when square) with corners
// (x0, y0)-(x1, y1), clipped to [cx0, cx1) x [cy0, cy1). Spans are sampled at
// pixel centres, so shapes are symmetric and the same at every size.
void stadium(const GfxRenderer& g, const float x0, const float y0, const float x1, const float y1, const bool black,
             const float cx0 = -kNone, const float cy0 = -kNone, const float cx1 = kNone, const float cy1 = kNone) {
  const float w = x1 - x0;
  const float h = y1 - y0;
  if (w <= 0 || h <= 0) return;
  const float r = std::min(w, h) / 2;
  const float midX = (x0 + x1) / 2;
  const float midY = (y0 + y1) / 2;
  const int top = static_cast<int>(floorf(std::max(y0, cy0)));
  const int bottom = static_cast<int>(ceilf(std::min(y1, cy1)));
  for (int py = top; py < bottom; ++py) {
    const float yc = py + 0.5f;
    if (yc < y0 || yc > y1 || yc < cy0 || yc > cy1) continue;
    float left;
    float right;
    if (h >= w) {
      const float dy = yc - std::clamp(yc, y0 + r, y1 - r);
      if (fabsf(dy) >= r) continue;
      const float half = sqrtf(r * r - dy * dy);
      left = midX - half;
      right = midX + half;
    } else {
      const float dy = yc - midY;
      if (fabsf(dy) >= r) continue;
      const float half = sqrtf(r * r - dy * dy);
      left = x0 + r - half;
      right = x1 - r + half;
    }
    const int lx = ir(std::max(left, cx0));
    const int rx = ir(std::min(right, cx1));
    if (rx > lx) g.fillRect(lx, py, rx - lx, 1, black);
  }
}

void dot(const GfxRenderer& g, const float cx, const float cy, const float r, const bool black) {
  stadium(g, cx - r, cy - r, cx + r, cy + r, black);
}

// A ring of outer radius r and width w, its inside cleared.
void ring(const GfxRenderer& g, const float cx, const float cy, const float r, const float w, const bool black) {
  dot(g, cx, cy, r, black);
  dot(g, cx, cy, r - w, !black);
}

// A band of width w along (x1, y1)-(x2, y2), flat ends.
void band(const GfxRenderer& g, const float x1, const float y1, const float x2, const float y2, const float w,
          const bool black) {
  const float dx = x2 - x1;
  const float dy = y2 - y1;
  const float len = sqrtf(dx * dx + dy * dy);
  if (len < 0.01f) return;
  const float nx = -dy / len * w / 2;
  const float ny = dx / len * w / 2;
  const int xs[4] = {ir(x1 + nx), ir(x2 + nx), ir(x2 - nx), ir(x1 - nx)};
  const int ys[4] = {ir(y1 + ny), ir(y2 + ny), ir(y2 - ny), ir(y1 - ny)};
  g.fillPolygon(xs, ys, 4, black);
}

// A stroke of width w with round ends.
void stroke(const GfxRenderer& g, const float x1, const float y1, const float x2, const float y2, const float w,
            const bool black) {
  band(g, x1, y1, x2, y2, w, black);
  dot(g, x1, y1, w / 2, black);
  dot(g, x2, y2, w / 2, black);
}

// An arc of radius r and width w from a0 to a1 degrees (0 = right, 90 = down), round ends.
void arc(const GfxRenderer& g, const float cx, const float cy, const float r, const float w, const float a0,
         const float a1, const bool black) {
  const float ro = r + w / 2;
  const float ri = std::max(0.0f, r - w / 2);
  const float r0 = a0 * kPi / 180;
  const float r1 = a1 * kPi / 180;
  for (int py = static_cast<int>(floorf(cy - ro)); py <= static_cast<int>(ceilf(cy + ro)); ++py) {
    for (int px = static_cast<int>(floorf(cx - ro)); px <= static_cast<int>(ceilf(cx + ro)); ++px) {
      const float dx = px + 0.5f - cx;
      const float dy = py + 0.5f - cy;
      const float d2 = dx * dx + dy * dy;
      if (d2 > ro * ro || d2 < ri * ri) continue;
      float a = atan2f(dy, dx);
      while (a < r0) a += 2 * kPi;
      if (a <= r1) g.drawPixel(px, py, black);
    }
  }
  dot(g, cx + r * cosf(r0), cy + r * sinf(r0), w / 2, black);
  dot(g, cx + r * cosf(r1), cy + r * sinf(r1), w / 2, black);
}

// The key capsule: the top half solid, the bottom half an outline with its own
// top edge, a seam of background between them (as the logo's capsule).
void keyHalves(const GfxRenderer& g, const float x0, const float y0, const float x1, const float y1, const float line,
               const bool black) {
  const float mid = (y0 + y1) / 2;
  const float seam = std::max(1.0f, line * 0.7f);
  stadium(g, x0, y0, x1, y1, black, -kNone, -kNone, kNone, mid - seam / 2);
  const float lower = mid + seam / 2;
  stadium(g, x0, y0, x1, y1, black, -kNone, lower, kNone, kNone);
  stadium(g, x0 + line, y0 + line, x1 - line, y1 - line, !black, -kNone, lower + line, kNone, kNone);
}

// A "z" of size s with its top-left at (x, y).
void letterZ(const GfxRenderer& g, const float x, const float y, const float s) {
  const float w = std::max(2.0f, s * 0.2f);
  stroke(g, x, y, x + s, y, w, true);
  stroke(g, x + s, y, x, y + s, w, true);
  stroke(g, x, y + s, x + s, y + s, w, true);
}

// The 24-unit icon grid.
struct Grid24 {
  float x;
  float y;
  float u;
  float X(const float v) const { return x + v * u; }
  float Y(const float v) const { return y + v * u; }
};

}  // namespace

void capsule(const GfxRenderer& g, const Rect& r, const Fill fill, const int line, const bool black) {
  const float x0 = r.x;
  const float y0 = r.y;
  const float x1 = r.x + r.width;
  const float y1 = r.y + r.height;
  if (fill == Fill::Solid) {
    stadium(g, x0, y0, x1, y1, black);
    return;
  }
  if (fill == Fill::Key && r.height > r.width) {
    keyHalves(g, x0, y0, x1, y1, static_cast<float>(line), black);
    return;
  }
  stadium(g, x0, y0, x1, y1, black);
  stadium(g, x0 + line, y0 + line, x1 - line, y1 - line, !black);
}

void segmentedCapsule(const GfxRenderer& g, const Rect& r, int segments, int filled, const int line) {
  segments = std::max(1, segments);
  filled = std::clamp(filled, 0, segments);
  capsule(g, r, Fill::Outline, line);
  if (filled == 0) return;
  const float gap = std::max(1.0f, line * 0.8f);
  const float x0 = r.x + line + gap;
  const float y0 = r.y + line + gap;
  const float x1 = r.x + r.width - line - gap;
  const float y1 = r.y + r.height - line - gap;
  if (x1 <= x0 || y1 <= y0) return;
  const bool vertical = r.height > r.width;
  const float span = vertical ? y1 - y0 : x1 - x0;
  const float cell = (span + gap) / segments;  // a cell and the gap after it
  for (int i = 0; i < filled; ++i) {
    if (vertical) {
      const float bottom = y1 - i * cell;
      stadium(g, x0, y0, x1, y1, true, -kNone, bottom - cell + gap, kNone, bottom);
    } else {
      const float left = x0 + i * cell;
      stadium(g, x0, y0, x1, y1, true, left, -kNone, left + cell - gap, kNone);
    }
  }
}

void mascot(const GfxRenderer& g, const int cx, const int cy, const int height, const Pose pose) {
  const float h = static_cast<float>(height);
  const float w = h / 1.65f;
  const float x0 = cx - w / 2;
  const float y0 = cy - h / 2;
  const float x1 = cx + w / 2;
  const float y1 = cy + h / 2;
  const float line = std::max(2.0f, w * 0.06f);
  keyHalves(g, x0, y0, x1, y1, line, true);

  // The face, white on the solid top half: eyes curved up when awake, down when closed.
  const float eyeY = y0 + h * 0.27f;
  const float eyeR = w * 0.085f;
  const float eyeW = std::max(1.5f, w * 0.05f);
  const bool closed = pose == Pose::Sleeping || pose == Pose::Listening;
  for (const float side : {-1.0f, 1.0f}) {
    const float ex = cx + side * w * 0.2f;
    if (closed) {
      arc(g, ex, eyeY - eyeR * 0.5f, eyeR, eyeW, 25, 155, false);
    } else {
      arc(g, ex, eyeY + eyeR * 0.5f, eyeR, eyeW, 205, 335, false);
    }
  }

  switch (pose) {
    case Pose::Thinking:
      dot(g, cx + w * 0.42f, y0 - h * 0.04f, w * 0.05f, true);
      dot(g, cx + w * 0.64f, y0 - h * 0.10f, w * 0.06f, true);
      dot(g, cx + w * 0.88f, y0 - h * 0.18f, w * 0.07f, true);
      break;
    case Pose::Listening:
      for (const float r : {w * 0.78f, w * 0.98f}) {
        arc(g, cx, cy - h * 0.12f, r, line, -32, 32, true);
        arc(g, cx, cy - h * 0.12f, r, line, 148, 212, true);
      }
      break;
    case Pose::Sleeping:
      letterZ(g, x1 + w * 0.05f, y0 + h * 0.02f, w * 0.16f);
      letterZ(g, x1 + w * 0.26f, y0 - h * 0.10f, w * 0.20f);
      letterZ(g, x1 + w * 0.52f, y0 - h * 0.25f, w * 0.25f);
      break;
    case Pose::Reading: {
      // A small open book held in front of the bottom half, two round hands.
      const float bw = w * 1.08f;
      const float bh = h * 0.22f;
      const float top = y0 + h * 0.6f;
      const float lip = bh * 0.1f;
      g.fillRect(ir(cx - bw / 2), ir(top), ir(bw), ir(bh + lip), false);
      const float bx0 = cx - bw / 2;
      const float bx1 = cx + bw / 2;
      stroke(g, cx, top + lip, bx0, top, line, true);
      stroke(g, bx0, top, bx0, top + bh, line, true);
      stroke(g, bx0, top + bh, cx, top + bh + lip, line, true);
      stroke(g, cx, top + bh + lip, bx1, top + bh, line, true);
      stroke(g, bx1, top + bh, bx1, top, line, true);
      stroke(g, bx1, top, cx, top + lip, line, true);
      stroke(g, cx, top + lip, cx, top + bh + lip, line, true);
      for (const float hx : {bx0, bx1}) {
        dot(g, hx, top + bh * 0.55f, w * 0.1f, true);
        dot(g, hx, top + bh * 0.55f, w * 0.1f - line, false);
      }
      break;
    }
    case Pose::Happy:
      break;
  }
}

void toggle(const GfxRenderer& g, const Rect& r, const bool on) {
  const float line = std::max(2.0f, r.height * 0.08f);
  const float pad = std::max(2.0f, r.height * 0.14f);
  const float knob = r.height - 2 * pad;
  const float cy = r.y + r.height / 2.0f;
  if (on) {
    capsule(g, r, Fill::Solid, 0);
    dot(g, r.x + r.width - pad - knob / 2, cy, knob / 2, false);
  } else {
    capsule(g, r, Fill::Outline, ir(line));
    ring(g, r.x + pad + knob / 2, cy, knob / 2, line, true);
  }
}

void pageDots(const GfxRenderer& g, const Rect& band, const int count, const int active, const int d) {
  if (count <= 0 || d <= 0) return;
  const float gap = d * 1.4f;
  const float wide = d * 3.0f;
  const float total = (count - 1) * (d + gap) + wide;
  float x = band.x + (band.width - total) / 2;
  const float y = band.y + (band.height - d) / 2.0f;
  for (int i = 0; i < count; ++i) {
    const float w = i == active ? wide : static_cast<float>(d);
    stadium(g, x, y, x + w, y + d, true);
    x += w + gap;
  }
}

int badgeWidth(const GfxRenderer& g, const int fontId, const char* text, const int height) {
  return std::max(height, g.getTextWidth(fontId, text) + height);
}

void badge(const GfxRenderer& g, const int x, const int y, const int height, const int fontId, const char* text) {
  const int w = badgeWidth(g, fontId, text, height);
  capsule(g, Rect{x, y, w, height}, Fill::Solid, 0);
  g.drawText(fontId, x + (w - g.getTextWidth(fontId, text)) / 2, ui::chrome::textTop(g, fontId, y, height), text,
             false);
}

void progress(const GfxRenderer& g, const Rect& r, const int percent) {
  const int segments = std::clamp(r.width / std::max(1, r.height), 5, 12);
  const int filled = (std::clamp(percent, 0, 100) * segments + 50) / 100;
  segmentedCapsule(g, r, segments, filled, std::max(2, r.height / 8));
}

void stateGlyph(const GfxRenderer& g, const int cx, const int cy, const int height, const State state) {
  const float h = static_cast<float>(height);
  const float w = h * 0.5f;
  const float line = std::max(2.0f, h * 0.07f);
  // Centred when the mark crosses the capsule, else shifted left to make room beside it.
  const float x0 = state == State::Offline ? cx - w / 2 : cx - w * 0.95f;
  const Rect body{ir(x0), ir(cy - h / 2), ir(w), ir(h)};
  capsule(g, body, Fill::Outline, ir(line));
  g.fillRect(body.x, ir(cy - line / 2), body.width, std::max(1, ir(line)), true);  // the seam
  switch (state) {
    case State::Offline:
      // A slash with a gap of background on each side, across the capsule.
      band(g, cx - w * 0.95f, cy + h * 0.44f, cx + w * 0.95f, cy - h * 0.44f, line * 3, false);
      stroke(g, cx - w * 0.95f, cy + h * 0.44f, cx + w * 0.95f, cy - h * 0.44f, line, true);
      break;
    case State::Done: {
      const float mx = x0 + w * 1.35f;
      stroke(g, mx, cy + h * 0.04f, mx + w * 0.28f, cy + h * 0.24f, line, true);
      stroke(g, mx + w * 0.28f, cy + h * 0.24f, mx + w * 0.8f, cy - h * 0.2f, line, true);
      break;
    }
    case State::Error: {
      const float mx = x0 + w * 1.5f;
      stroke(g, mx, cy - h * 0.36f, mx, cy + h * 0.1f, line * 1.2f, true);
      dot(g, mx, cy + h * 0.32f, line * 0.8f, true);
      break;
    }
  }
}

void icon(const GfxRenderer& g, const Icon which, const int x, const int y, const int size, const bool black) {
  const Grid24 q{static_cast<float>(x), static_cast<float>(y), size / 24.0f};
  const float sw = std::max(1.5f, 2.0f * q.u);
  const int lineW = std::max(1, ir(sw));
  auto seg = [&](const float ax, const float ay, const float bx, const float by) {
    stroke(g, q.X(ax), q.Y(ay), q.X(bx), q.Y(by), sw, black);
  };
  auto box = [&](const float ax, const float ay, const float bx, const float by, const float radius) {
    g.drawRoundedRect(ir(q.X(ax)), ir(q.Y(ay)), ir(q.X(bx)) - ir(q.X(ax)), ir(q.Y(by)) - ir(q.Y(ay)), lineW,
                      ir(radius * q.u), black);
  };
  auto cap = [&](const float ax, const float ay, const float bx, const float by, const Fill fill) {
    capsule(g, Rect{ir(q.X(ax)), ir(q.Y(ay)), ir(q.X(bx)) - ir(q.X(ax)), ir(q.Y(by)) - ir(q.Y(ay))}, fill, lineW, black);
  };
  switch (which) {
    case Icon::Assistant:
      cap(4, 3, 11, 21, Fill::Key);
      arc(g, q.X(12), q.Y(12), 4.5f * q.u, sw, -40, 40, black);
      arc(g, q.X(12), q.Y(12), 8.5f * q.u, sw, -40, 40, black);
      break;
    case Icon::Capsule: {
      // A capsule at 45 degrees: its lower-left half solid, a seam, the other half an outline.
      const float ax = q.X(7.5f), ay = q.Y(16.5f), bx = q.X(16.5f), by = q.Y(7.5f);
      const float cw = 8.0f * q.u;
      stroke(g, ax, ay, bx, by, cw, black);
      stroke(g, ax, ay, bx, by, cw - 2 * sw, !black);
      const float len = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
      const float dx = (bx - ax) / len, dy = (by - ay) / len;
      const float mx = (ax + bx) / 2, my = (ay + by) / 2;
      const float seam = std::max(1.0f, sw * 0.7f);
      dot(g, ax, ay, cw / 2, black);
      band(g, ax, ay, mx - dx * seam / 2, my - dy * seam / 2, cw, black);
      // The outline half's own edge at the seam.
      const float ex = mx + dx * (seam / 2 + sw / 2), ey = my + dy * (seam / 2 + sw / 2);
      band(g, ex + dy * cw / 2, ey - dx * cw / 2, ex - dy * cw / 2, ey + dx * cw / 2, sw, black);
      break;
    }
    case Icon::Moment:
      box(3, 7, 21, 19.5f, 3);
      box(8, 4, 14.5f, 7.5f, 1.5f);
      ring(g, q.X(12), q.Y(13.2f), 3.8f * q.u + sw / 2, sw, black);
      break;
    case Icon::Todo:
      box(4, 4, 20, 20, 4);
      seg(8, 12.5f, 11, 15.5f);
      seg(11, 15.5f, 16.5f, 9);
      break;
    case Icon::Reading:
      seg(12, 7, 3, 5);
      seg(3, 5, 3, 18);
      seg(3, 18, 12, 20);
      seg(12, 20, 21, 18);
      seg(21, 18, 21, 5);
      seg(21, 5, 12, 7);
      seg(12, 7, 12, 20);
      break;
    case Icon::Weather: {
      // The sun first: the cloud's white inside covers what is behind it.
      ring(g, q.X(15), q.Y(8.5f), 3.4f * q.u + sw / 2, sw, black);
      for (const float a : {-150.0f, -100.0f, -50.0f, 0.0f}) {
        const float rad = a * kPi / 180;
        seg(15 + 5.6f * cosf(rad), 8.5f + 5.6f * sinf(rad), 15 + 7.4f * cosf(rad), 8.5f + 7.4f * sinf(rad));
      }
      const float grow = sw / 2 / q.u;
      for (const bool outer : {true, false}) {
        const float e = outer ? grow : -grow;
        const bool ink = outer ? black : !black;
        stadium(g, q.X(3 - e), q.Y(14 - e), q.X(20 + e), q.Y(20.5f + e), ink);
        dot(g, q.X(8.5f), q.Y(14.5f), (3.3f + e) * q.u, ink);
        dot(g, q.X(13), q.Y(13), (4.4f + e) * q.u, ink);
      }
      break;
    }
    case Icon::Settings: {
      for (int i = 0; i < 6; ++i) {
        const float rad = (i * 60.0f + 30.0f) * kPi / 180;
        stroke(g, q.X(12 + 6.5f * cosf(rad)), q.Y(12 + 6.5f * sinf(rad)), q.X(12 + 9.2f * cosf(rad)),
               q.Y(12 + 9.2f * sinf(rad)), 3.6f * q.u, black);
      }
      dot(g, q.X(12), q.Y(12), 7.6f * q.u, black);
      dot(g, q.X(12), q.Y(12), 7.6f * q.u - sw, !black);
      ring(g, q.X(12), q.Y(12), 2.8f * q.u + sw / 2, sw, black);
      break;
    }
    case Icon::Apps:
      box(3, 3, 10.5f, 10.5f, 2);
      box(13.5f, 3, 21, 10.5f, 2);
      box(3, 13.5f, 10.5f, 21, 2);
      cap(14.75f, 13.5f, 19.75f, 21, Fill::Key);
      break;
  }
}

void wallpaper(GfxRenderer& g, const Wall wall, const int batteryPercent) {
  const int W = g.getScreenWidth();
  const int H = g.getScreenHeight();
  const float u = W / 480.0f;  // the 480-wide design
  g.clearScreen();
  const int lockupH = ir(30 * u);
  auto lockupAt = [&](const int left, const int top) { BoBoBrand::drawLockup(g, left, top, lockupH); };
  auto lockupCentred = [&](const int top) { lockupAt((W - BoBoBrand::lockupWidth(lockupH)) / 2, top); };
  switch (wall) {
    case Wall::CapsuleField: {
      // A field of capsules; a fixed few are keys. The lockup sits on a white band below.
      const float cw = 26 * u, ch = 46 * u, gx = 24 * u, gy = 26 * u;
      const float bandH = 130 * u;
      const int cols = std::max(1, static_cast<int>((W - gx) / (cw + gx)));
      const int rows = std::max(1, static_cast<int>((H - bandH - gy) / (ch + gy)));
      const float left = (W - (cols * cw + (cols - 1) * gx)) / 2;
      const float top = (H - bandH - (rows * ch + (rows - 1) * gy)) / 2;
      const int line = std::max(2, ir(3 * u));
      for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
          const int i = row * cols + col;
          const bool key = (i * 37 + row * 5 + 11) % 9 == 0;
          capsule(g, Rect{ir(left + col * (cw + gx)), ir(top + row * (ch + gy)), ir(cw), ir(ch)},
                  key ? Fill::Key : Fill::Outline, line);
        }
      }
      lockupCentred(H - ir(bandH / 2) - lockupH / 2);
      break;
    }
    case Wall::Key: {
      // One large key at the right edge, where the device's AI key is.
      const AiKeyAnchor anchor = aiKeyAnchor(g);
      const int along = anchor.edge == AiKeyAnchor::Edge::Right ? anchor.along : H / 3;
      const float kw = 150 * u, kh = 270 * u;
      const int top = std::clamp(ir(along - kh / 2), ir(40 * u), H - ir(kh + 160 * u));
      capsule(g, Rect{ir(W - kw * 0.62f), top, ir(kw), ir(kh)}, Fill::Key, std::max(3, ir(10 * u)));
      lockupAt(ir(40 * u), H - ir(80 * u));
      break;
    }
    case Wall::Pixels: {
      // An even grid of pixels, a white capsule window in the middle with the lockup.
      const float pitch = 16 * u;
      const float r = std::max(1.0f, 1.8f * u);
      for (float py = pitch / 2; py < H; py += pitch) {
        for (float px = pitch / 2; px < W; px += pitch) dot(g, px, py, r, true);
      }
      const int bigH = ir(44 * u);
      const int ww = BoBoBrand::lockupWidth(bigH) + ir(80 * u);
      const int wh = ir(110 * u);
      const Rect window{(W - ww) / 2, (H - wh) / 2, ww, wh};
      g.fillRoundedRect(window.x - ir(8 * u), window.y - ir(8 * u), window.width + ir(16 * u), window.height + ir(16 * u),
                        (window.height + ir(16 * u)) / 2, Color::White);
      g.drawRoundedRect(window.x, window.y, window.width, window.height, std::max(2, ir(3 * u)), window.height / 2, true);
      BoBoBrand::drawLockup(g, (W - BoBoBrand::lockupWidth(bigH)) / 2, (H - bigH) / 2, bigH);
      break;
    }
    case Wall::Sleeping:
      mascot(g, W / 2 - ir(20 * u), H * 45 / 100, ir(230 * u), Pose::Sleeping);
      lockupCentred(H - ir(110 * u));
      break;
    case Wall::Battery: {
      // The charge as a capsule battery: four cells, the percentage under it.
      const int pct = std::clamp(batteryPercent, 0, 100);
      const int bw = ir(130 * u), bh = ir(280 * u);
      const int top = H * 40 / 100 - bh / 2;
      segmentedCapsule(g, Rect{(W - bw) / 2, top, bw, bh}, 4, (pct + 24) / 25, std::max(3, ir(9 * u)));
      char text[8];
      snprintf(text, sizeof(text), "%d%%", pct);
      g.drawCenteredText(UI_12_FONT_ID, top + bh + ir(28 * u), text, true, EpdFontFamily::BOLD);
      lockupCentred(H - ir(110 * u));
      break;
    }
    case Wall::Count:
      break;
  }
}

int galleryPages() { return 2 + static_cast<int>(Wall::Count); }

void gallery(GfxRenderer& g, const int page) {
  const int W = g.getScreenWidth();
  const float u = W / 480.0f;
  auto px = [&](const float v) { return ir(v * u); };
  if (page >= 2) {
    wallpaper(g, static_cast<Wall>(std::min(page - 2, static_cast<int>(Wall::Count) - 1)), 72);
    return;
  }
  g.clearScreen();
  if (page == 1) {
    // Listening's sound arcs reach furthest to the sides: it takes the middle of the top row.
    const Pose poses[] = {Pose::Happy, Pose::Listening, Pose::Thinking, Pose::Reading, Pose::Sleeping};
    const int xs[] = {90, 240, 390, 150, 330};
    const int ys[] = {210, 210, 210, 520, 520};
    for (int i = 0; i < 5; ++i) mascot(g, px(xs[i]), px(ys[i]), px(150), poses[i]);
    return;
  }
  // Page 0: the icons at 24, 40 and 64 px, then the UI parts and the empty states.
  const Icon icons[] = {Icon::Assistant, Icon::Capsule, Icon::Moment, Icon::Todo,
                        Icon::Reading,   Icon::Weather, Icon::Settings, Icon::Apps};
  for (int i = 0; i < 8; ++i) icon(g, icons[i], px(24 + i * 56), px(24), px(24));
  for (int i = 0; i < 8; ++i) icon(g, icons[i], px(16 + i * 57), px(70), px(40));
  for (int i = 0; i < 8; ++i) icon(g, icons[i], px(40 + (i % 4) * 108), px(136 + (i / 4) * 84), px(64));
  toggle(g, Rect{px(40), px(320), px(72), px(38)}, false);
  toggle(g, Rect{px(132), px(320), px(72), px(38)}, true);
  pageDots(g, Rect{px(230), px(320), px(220), px(38)}, 5, 2, px(9));
  badge(g, px(40), px(386), px(30), SMALL_FONT_ID, "3");
  badge(g, px(90), px(386), px(30), SMALL_FONT_ID, "12");
  progress(g, Rect{px(160), px(390), px(140), px(22)}, 30);
  progress(g, Rect{px(316), px(390), px(140), px(22)}, 70);
  stateGlyph(g, px(90), px(500), px(80), State::Offline);
  stateGlyph(g, px(240), px(500), px(80), State::Done);
  stateGlyph(g, px(390), px(500), px(80), State::Error);
  segmentedCapsule(g, Rect{px(60), px(600), px(60), px(130)}, 4, 3, px(5));
  capsule(g, Rect{px(160), px(600), px(40), px(70)}, Fill::Key, px(4));
  capsule(g, Rect{px(220), px(600), px(40), px(70)}, Fill::Outline, px(4));
  capsule(g, Rect{px(280), px(600), px(40), px(70)}, Fill::Solid, px(4));
  BoBoBrand::drawLogo(g, px(340), px(600), px(100));
}

}  // namespace brand
