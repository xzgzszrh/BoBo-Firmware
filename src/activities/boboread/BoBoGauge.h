#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// 主页's 阅读目标 gauge (an upper half ring, UI.md C6) and the title row's
// mini goal ring (a full circle, C7), as a pure row raster: no renderer, no
// buffer, no allocation, the same on every board and tested on the host
// (test/boboread_home).
//
// The band is rMid +- half around (cx, cy). The half ring runs from its left
// end over the top to its right end; the full ring from 12 o'clock clockwise.
// The fill covers the first `permille` of it; the track the rest. Both ends of
// the half ring and the fill's end are round caps. Pixel rule: a pixel is
// sampled at 4 x 4 subpixel centres when a boundary passes within a pixel of
// it, else at its centre alone; Fill when >= 6 of 16 samples fill, else Track
// when >= 8 are on the band at all, else nothing (the page shows through).
namespace boboread::gauge {

enum class Ink : uint8_t { None = 0, Track = 1, Fill = 2 };

struct Ring {
  float cx = 0, cy = 0;  // pixel (x, y) covers [x, x + 1) x [y, y + 1)
  float rMid = 0;        // radius through the middle of the band
  float half = 0;        // half the band's width
  bool full = false;     // false: the upper half ring; true: a whole circle
  int permille = 0;      // 0..1000
};

class Raster {
 public:
  explicit Raster(const Ring& ring) : r_(ring) {
    p_ = std::clamp(ring.permille, 0, 1000) / 1000.0f;
    endPoint(0.0f, sx_, sy_);
    endPoint(1.0f, ex_, ey_);
    endPoint(p_, fx_, fy_);
    rIn_ = r_.rMid - r_.half;
    rOut_ = r_.rMid + r_.half;
  }

  // Bounding box of everything the ring can ink (half-open).
  int left() const { return static_cast<int>(std::floor(r_.cx - rOut_)) - 1; }
  int right() const { return static_cast<int>(std::ceil(r_.cx + rOut_)) + 1; }
  int top() const { return static_cast<int>(std::floor(r_.cy - rOut_)) - 1; }
  int bottom() const {
    return static_cast<int>(std::ceil(r_.full ? r_.cy + rOut_ : r_.cy + r_.half)) + 1;
  }

  Ink pixel(const int x, const int y) const {
    const float px = x + 0.5f, py = y + 0.5f;
    if (!nearEdge(px, py)) return sample(px, py);
    int fill = 0, band = 0;
    for (int j = 0; j < 4; ++j) {
      for (int i = 0; i < 4; ++i) {
        const Ink ink = sample(x + (i + 0.5f) / 4.0f, y + (j + 0.5f) / 4.0f);
        fill += ink == Ink::Fill;
        band += ink != Ink::None;
      }
    }
    if (fill >= 6) return Ink::Fill;
    return band >= 8 ? Ink::Track : Ink::None;
  }

  // Row y within [x0, x1) as runs run(x, len, ink) of Track / Fill; only the
  // annulus around the centre is looked at.
  template <typename Run>
  void row(const int y, int x0, int x1, Run&& run) const {
    if (y < top() || y >= bottom()) return;
    const float dy = y + 0.5f - r_.cy;
    const float ro = rOut_ + 1.5f, ri = std::max(0.0f, rIn_ - 1.5f);
    if (dy * dy > ro * ro) return;
    const float wOut = std::sqrt(ro * ro - dy * dy);
    const float wIn = dy * dy < ri * ri ? std::sqrt(ri * ri - dy * dy) : 0.0f;
    const int spans[2][2] = {
        {static_cast<int>(std::floor(r_.cx - wOut)), static_cast<int>(std::ceil(r_.cx - wIn))},
        {static_cast<int>(std::floor(r_.cx + wIn)), static_cast<int>(std::ceil(r_.cx + wOut))}};
    int start = 0, len = 0;
    Ink cur = Ink::None;
    const auto flush = [&]() {
      if (cur != Ink::None && len > 0) run(start, len, cur);
      cur = Ink::None;
      len = 0;
    };
    int last = x0 - 1;
    for (const auto& span : spans) {
      const int a = std::max({x0, span[0], last + 1}), b = std::min(x1, span[1] + 1);
      for (int x = a; x < b; ++x) {
        const Ink ink = pixel(x, y);
        if (ink == cur && x == start + len) {
          ++len;
        } else {
          flush();
          cur = ink;
          start = x;
          len = 1;
        }
        last = x;
      }
    }
    flush();
  }

 private:
  static constexpr float kPi = 3.14159265358979f;

  // The band's centre line at arc position t (0..1).
  void endPoint(const float t, float& x, float& y) const {
    if (r_.full) {
      const float a = t * 2.0f * kPi;  // clockwise from 12 o'clock
      x = r_.cx + r_.rMid * std::sin(a);
      y = r_.cy - r_.rMid * std::cos(a);
    } else {
      const float a = kPi * (1.0f - t);  // from the left end over the top
      x = r_.cx + r_.rMid * std::cos(a);
      y = r_.cy - r_.rMid * std::sin(a);
    }
  }

  static float dist(const float ax, const float ay, const float bx, const float by) {
    return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
  }

  Ink sample(const float x, const float y) const {
    const float dx = x - r_.cx, up = r_.cy - y;
    const float d = std::sqrt(dx * dx + up * up);
    const bool inBand = d >= rIn_ && d <= rOut_;
    bool onArc = false;
    float t = 0.0f;
    if (inBand) {
      if (r_.full) {
        float a = std::atan2(dx, up);  // clockwise from 12 o'clock
        if (a < 0) a += 2.0f * kPi;
        t = a / (2.0f * kPi);
        onArc = true;
      } else if (up >= 0.0f) {
        t = 1.0f - std::atan2(up, dx) / kPi;
        onArc = true;
      }
    }
    const bool nearStart = dist(x, y, sx_, sy_) <= r_.half;
    const bool startCap = !r_.full && nearStart;
    const bool endCap = !r_.full && dist(x, y, ex_, ey_) <= r_.half;
    const bool fillCap = p_ > 0.0f && dist(x, y, fx_, fy_) <= r_.half;
    bool fill = false;
    if (p_ > 0.0f) {
      // nearStart: the fill's round start cap (on the full ring it reaches back past 12 o'clock).
      fill = (onArc && t <= p_) || fillCap || nearStart;
      if (p_ >= 1.0f) fill = fill || onArc || endCap;
    }
    if (fill) return Ink::Fill;
    return onArc || startCap || endCap ? Ink::Track : Ink::None;
  }

  // A boundary passes within a pixel of (x, y): the band's circles, the caps,
  // the half ring's base line, the fill's end and the full ring's start.
  bool nearEdge(const float x, const float y) const {
    constexpr float kNear = 0.75f;
    const float dx = x - r_.cx, up = r_.cy - y;
    const float d = std::sqrt(dx * dx + up * up);
    if (std::fabs(d - rIn_) < kNear || std::fabs(d - rOut_) < kNear) return true;
    if (!r_.full) {
      if (std::fabs(dist(x, y, sx_, sy_) - r_.half) < kNear || std::fabs(dist(x, y, ex_, ey_) - r_.half) < kNear)
        return true;
      if (std::fabs(up) < kNear && d > rIn_ - kNear && d < rOut_ + kNear) return true;
    } else if (p_ > 0.0f && (std::fabs(dist(x, y, sx_, sy_) - r_.half) < kNear ||
                             (std::fabs(dx) < kNear && up > 0.0f && d > rIn_ - kNear && d < rOut_ + kNear))) {
      return true;
    }
    if (p_ > 0.0f && p_ < 1.0f) {
      if (std::fabs(dist(x, y, fx_, fy_) - r_.half) < kNear) return true;
      // Perpendicular distance to the ray from the centre through the fill's end.
      const float fx = fx_ - r_.cx, fu = r_.cy - fy_;
      const float len = std::sqrt(fx * fx + fu * fu);
      if (len > 0.0f && dx * fx + up * fu > 0.0f && std::fabs(dx * fu - up * fx) / len < kNear) return true;
    }
    return false;
  }

  Ring r_;
  float p_ = 0.0f;
  float rIn_ = 0.0f, rOut_ = 0.0f;
  float sx_ = 0, sy_ = 0, ex_ = 0, ey_ = 0, fx_ = 0, fy_ = 0;
};

// The 1-bit light-grey track: one pixel in four (a 2 x 2 lattice on screen
// coordinates, so neighbouring shapes line up).
inline bool trackDot(const int x, const int y) { return (x & 1) == 0 && (y & 1) == 0; }

}  // namespace boboread::gauge
