#include "WeatherIconUi.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>

#include "components/UiChrome.h"

namespace ui::weathericon {
namespace {

namespace chrome = ui::chrome;
using weather::Icon;

// Geometry in fractions of the icon square.
struct Pen {
  const GfxRenderer& r;
  int x, y, s, w;
  int X(const float f) const { return x + static_cast<int>(std::lround(f * s)); }
  int Y(const float f) const { return y + static_cast<int>(std::lround(f * s)); }
  int L(const float f) const { return std::max(1, static_cast<int>(std::lround(f * s))); }
};

void disc(const GfxRenderer& r, const int cx, const int cy, const int radius, const bool black = true) {
  if (radius > 0) chrome::fillCircle(r, cx - radius, cy - radius, radius * 2, black);
}

// A round-capped stroke.
void stroke(const Pen& p, const int x1, const int y1, const int x2, const int y2, const int width) {
  p.r.drawLine(x1, y1, x2, y2, width, true);
  if (width >= 3) {
    disc(p.r, x1, y1, width / 2);
    disc(p.r, x2, y2, width / 2);
  }
}

// Core ring of radius `core` and eight rays from `from` to `to` (all in fractions).
void sun(const Pen& p, const float cx, const float cy, const float core, const float from, const float to) {
  const int r = p.L(core);
  chrome::strokeCircle(p.r, p.X(cx) - r, p.Y(cy) - r, r * 2, p.w, true);
  constexpr float kStep = 3.14159265f / 4;
  for (int i = 0; i < 8; ++i) {
    const float c = std::cos(kStep * i), s = std::sin(kStep * i);
    stroke(p, p.X(cx + c * from), p.Y(cy + s * from), p.X(cx + c * to), p.Y(cy + s * to), p.w);
  }
}

// Outlined crescent (the disc minus a bite from its upper right), set pixel by pixel so the tips stay
// clean: inside the disc and outside the bite, but not inside the same shape shrunk by the stroke.
void moon(const Pen& p, const float cx, const float cy, const float radius) {
  const float r = radius * p.s;
  const float ax = p.x + cx * p.s, ay = p.y + cy * p.s;
  const float bx = ax + r * 0.48f, by = ay - r * 0.48f, bite = r * 0.78f;
  const float w = static_cast<float>(p.w);
  const float outer2 = r * r, inner2 = (r - w) * (r - w);
  const float bite2 = bite * bite, biteOut2 = (bite + w) * (bite + w);
  const int x0 = static_cast<int>(ax - r) - 1, x1 = static_cast<int>(ax + r) + 1;
  const int y0 = static_cast<int>(ay - r) - 1, y1 = static_cast<int>(ay + r) + 1;
  for (int py = y0; py <= y1; ++py) {
    for (int px = x0; px <= x1; ++px) {
      const float fx = px + 0.5f, fy = py + 0.5f;
      const float d1 = (fx - ax) * (fx - ax) + (fy - ay) * (fy - ay);
      const float d2 = (fx - bx) * (fx - bx) + (fy - by) * (fy - by);
      if (d1 <= outer2 && d2 >= bite2 && !(d1 <= inner2 && d2 >= biteOut2)) p.r.drawPixel(px, py, true);
    }
  }
}

// Outlined cloud with its outer box `width` wide (about 0.6 x width tall) at (left, top). A base capsule and
// two bumps grown by the stroke in black, then the shapes themselves in white: the inside is white (it
// covers what lies behind it) and no inner arc of an overlapping shape is left over.
void cloud(const Pen& p, const float left, const float top, const float width) {
  const int ox = p.X(left) + p.w, oy = p.Y(top) + p.w;
  const int u = p.L(width) - p.w * 2;
  auto at = [u](const float f) { return static_cast<int>(std::lround(f * u)); };
  for (int pass = 0; pass < 2; ++pass) {
    const int grow = pass ? 0 : p.w;
    const bool black = pass == 0;
    p.r.fillRoundedRect(ox + at(0.04f) - grow, oy + at(0.30f) - grow, at(0.92f) + grow * 2, at(0.30f) + grow * 2,
                        at(0.15f) + grow, black ? Color::Black : Color::White);
    disc(p.r, ox + at(0.32f), oy + at(0.33f), at(0.19f) + grow, black);
    disc(p.r, ox + at(0.60f), oy + at(0.26f), at(0.24f) + grow, black);
  }
}

// Snow and hail as round dots (like the website's Lucide icons).
void dots(const Pen& p, const float (*at)[2], const int count) {
  const int r = p.w / 2 + 1;
  for (int i = 0; i < count; ++i) disc(p.r, p.X(at[i][0]), p.Y(at[i][1]), r);
}

// A slanted rain stroke from (x, y0) down to y1.
void drop(const Pen& p, const float x, const float y0, const float y1, const float slant, const int width) {
  stroke(p, p.X(x), p.Y(y0), p.X(x + slant), p.Y(y1), width);
}

}  // namespace

void draw(const GfxRenderer& renderer, const Icon icon, const int x, const int y, const int size) {
  if (size <= 0) return;
  const Pen p{renderer, x, y, size, std::max(2, (size * 11 + 100) / 200)};
  switch (icon) {
    case Icon::Sun:
      sun(p, 0.5f, 0.5f, 0.19f, 0.29f, 0.44f);
      return;
    case Icon::Moon:
      moon(p, 0.46f, 0.54f, 0.34f);
      return;
    case Icon::Partly:
      sun(p, 0.34f, 0.34f, 0.14f, 0.21f, 0.31f);
      cloud(p, 0.24f, 0.40f, 0.74f);
      return;
    case Icon::PartlyNight:
      moon(p, 0.34f, 0.36f, 0.24f);
      cloud(p, 0.24f, 0.40f, 0.74f);
      return;
    case Icon::Fog:
      cloud(p, 0.10f, 0.04f, 0.80f);
      stroke(p, p.X(0.14f), p.Y(0.68f), p.X(0.86f), p.Y(0.68f), p.w);
      stroke(p, p.X(0.26f), p.Y(0.84f), p.X(0.74f), p.Y(0.84f), p.w);
      return;
    case Icon::Cloud:
      cloud(p, 0.05f, 0.23f, 0.90f);
      return;
    default:
      break;
  }
  // Precipitation and thunder: the cloud in the upper part, the rest below it.
  cloud(p, 0.07f, 0.06f, 0.86f);
  switch (icon) {
    case Icon::Drizzle: {
      // Short dashes.
      static constexpr float kDashes[][2] = {{0.30f, 0.68f}, {0.50f, 0.76f}, {0.70f, 0.68f}, {0.40f, 0.88f}, {0.60f, 0.88f}};
      for (const auto& d : kDashes) stroke(p, p.X(d[0]), p.Y(d[1]), p.X(d[0]), p.Y(d[1] + 0.06f), p.w);
      return;
    }
    case Icon::Rain:
      for (const float dx : {0.32f, 0.52f, 0.72f}) drop(p, dx, 0.68f, 0.90f, -0.06f, p.w);
      return;
    case Icon::HeavyRain:
      for (const float dx : {0.26f, 0.44f, 0.62f, 0.80f}) drop(p, dx, 0.66f, 0.96f, -0.09f, p.w + 1);
      return;
    case Icon::Snow: {
      static constexpr float kFlakes[][2] = {{0.30f, 0.72f}, {0.50f, 0.78f}, {0.70f, 0.72f}, {0.40f, 0.92f}, {0.60f, 0.92f}};
      dots(p, kFlakes, 5);
      return;
    }
    case Icon::Sleet: {
      static constexpr float kHail[][2] = {{0.62f, 0.74f}, {0.68f, 0.90f}};
      drop(p, 0.36f, 0.68f, 0.92f, -0.06f, p.w);
      dots(p, kHail, 2);
      return;
    }
    case Icon::Thunder: {
      const float bx[] = {0.56f, 0.36f, 0.50f, 0.42f, 0.68f, 0.53f, 0.62f};
      const float by[] = {0.50f, 0.78f, 0.78f, 0.98f, 0.66f, 0.66f, 0.50f};
      int xs[7], ys[7];
      for (int i = 0; i < 7; ++i) {
        xs[i] = p.X(bx[i]);
        ys[i] = p.Y(by[i]);
      }
      renderer.fillPolygon(xs, ys, 7, true);
      return;
    }
    default:
      return;
  }
}

}  // namespace ui::weathericon
