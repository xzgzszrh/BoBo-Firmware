#include "ArcMenu.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace arcmenu {
namespace {

constexpr float kDegToRad = 3.14159265358979f / 180.0f;
// A subpixel centre is at most 0.375 * sqrt(2) = 0.53 px from its pixel's centre: a pixel whose centre is further
// than this from every boundary has all 16 subpixels on the same side of each, so its centre decides.
constexpr float kNear = 0.6f;

float sq(const float v) { return v * v; }

}  // namespace

Layout layout(const Spec& s, const Hand hand, const int screenW, const int screenH, const int petW, const int petH,
              const int originX) {
  Layout l;
  l.s = s;
  l.hand = hand;
  l.w = screenW;
  l.h = screenH;
  const bool left = hand == Hand::Left;
  l.pivotX = left ? originX : originX + screenW;
  l.pivotY = screenH;
  for (int k = 0; k < kKeyCount; ++k) {
    // From the side edge (straight up from the pivot, -90 degrees) toward the bottom edge (-180 right, 0 left).
    const float a = (-90.0f + (left ? kKeyDegrees[k] : -kKeyDegrees[k])) * kDegToRad;
    l.keyX[k] = l.pivotX + s.rMid * std::cos(a);
    l.keyY[k] = l.pivotY + s.rMid * std::sin(a);
  }
  const float k = kPetFraction * (s.rMid - s.disc / 2.0f);
  l.petX = left ? l.pivotX + k : l.pivotX - k;
  l.petY = l.pivotY - k;
  if (petW > 0 && petH > 0)
    l.pet = {static_cast<int>(std::lround(l.petX - petW / 2.0f)), static_cast<int>(std::lround(l.petY - petH / 2.0f)),
             petW, petH};

  // Bounds: the band's square at the corner (+1 px: a pixel just outside rOut can still be partly covered), the
  // keys with their gaps and the key-mode highlight ring outside them (2 x edge), 团子 with its halo and the
  // highlight frame around it (halo + 2); clipped to the screen.
  const int r = l.rOut() + 1;
  int x0 = l.pivotX - (left ? 0 : r), x1 = l.pivotX + (left ? r : 0), y0 = screenH - r, y1 = screenH;
  const int gap = s.disc / 2 + 2 * s.line + 2 * s.edge + 1;
  for (int i = 0; i < kKeyCount; ++i) {
    x0 = std::min(x0, static_cast<int>(std::floor(l.keyX[i])) - gap);
    x1 = std::max(x1, static_cast<int>(std::ceil(l.keyX[i])) + gap);
    y0 = std::min(y0, static_cast<int>(std::floor(l.keyY[i])) - gap);
  }
  if (l.pet.w > 0) {
    const int m = s.petHalo + 2;
    x0 = std::min(x0, l.pet.x - m);
    x1 = std::max(x1, l.pet.x + l.pet.w + m);
    y0 = std::min(y0, l.pet.y - m);
  }
  x0 = std::max(originX, x0);
  y0 = std::max(0, y0);
  x1 = std::min(originX + screenW, x1);
  y1 = std::min(screenH, y1);
  l.bounds = {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
  return l;
}

Raster::Raster(const Layout& l) : l_(l) {
  const Spec& s = l.s;
  const float rm = s.rMid, rOut = s.rMid + s.band / 2.0f, half = s.line / 2.0f;
  const float gap = s.disc / 2.0f + 2.0f * s.line, disc = s.disc / 2.0f;
  const float radii[7] = {rm, rOut - s.edge, rOut, rm - half, rm + half, gap, disc};
  rMid2_ = sq(radii[0]);
  rEdge2_ = sq(radii[1]);
  rOut2_ = sq(radii[2]);
  trackLo2_ = sq(radii[3]);
  trackHi2_ = sq(radii[4]);
  gap2_ = sq(radii[5]);
  disc2_ = sq(radii[6]);
  reach_ = gap + 1.0f;
  // A subpixel is <= 0.53 px from its pixel's centre: pixels further than gap + 2 inside the track or 1.5 outside
  // the band have no painted subpixel (Keep).
  rLo2_ = sq(std::max(0.0f, rm - gap - 2.0f));
  rHi2_ = sq(rOut + 1.5f);
  for (int i = 0; i < 7; ++i) {
    radius_[i] = radii[i];
    near_[i][0] = sq(std::max(0.0f, radii[i] - kNear));
    near_[i][1] = sq(radii[i] + kNear);
  }
}

int Raster::nearRanges(const int y, const int x0, const int x1, int* a, int* b) const {
  const float cy = y + 0.5f;
  int n = 0;
  bool overflow = false;
  const auto add = [&](const float cx, const float ccy, const float r) {
    const float ddy = cy - ccy, d2 = ddy * ddy, ro = r + kNear, ri = std::max(0.0f, r - kNear);
    if (d2 >= ro * ro) return;
    const float wo = std::sqrt(ro * ro - d2), wi = d2 < ri * ri ? std::sqrt(ri * ri - d2) : 0.0f;
    // Pixel centres x + 0.5 in [cx - wo, cx - wi] and [cx + wi, cx + wo], plus one pixel on each end.
    const float spans[2][2] = {{cx - wo, cx - wi}, {cx + wi, cx + wo}};
    for (const auto& s : spans) {
      const int lo = std::max(x0, static_cast<int>(std::floor(s[0] - 0.5f)) - 1);
      const int hi = std::min(x1, static_cast<int>(std::ceil(s[1] - 0.5f)) + 2);
      if (hi <= lo) continue;
      if (n == kMaxNear) {
        overflow = true;
        return;
      }
      a[n] = lo;
      b[n] = hi;
      ++n;
    }
  };
  for (int i = 0; i < 5; ++i) add(static_cast<float>(l_.pivotX), static_cast<float>(l_.pivotY), radius_[i]);
  for (int k = 0; k < kKeyCount; ++k) {
    add(l_.keyX[k], l_.keyY[k], radius_[5]);
    add(l_.keyX[k], l_.keyY[k], radius_[6]);
  }
  if (overflow) return -1;
  for (int i = 1; i < n; ++i)
    for (int j = i; j > 0 && a[j] < a[j - 1]; --j) {
      std::swap(a[j], a[j - 1]);
      std::swap(b[j], b[j - 1]);
    }
  int m = 0;
  for (int i = 0; i < n; ++i) {
    if (m && a[i] <= b[m - 1]) {
      b[m - 1] = std::max(b[m - 1], b[i]);
    } else {
      a[m] = a[i];
      b[m] = b[i];
      ++m;
    }
  }
  return m;
}

// The mockup's paint order at one subpixel centre: 0 nothing, 1 white, 2 black.
uint8_t Raster::paintAt(const float sx, const float sy, const int key) const {
  uint8_t s = 0;
  const float d2 = sq(sx - l_.pivotX) + sq(sy - l_.pivotY);
  if (d2 >= rMid2_ && d2 <= rOut2_) s = d2 <= rEdge2_ ? 1 : 2;  // black band, then white inside its edge
  if (d2 >= trackLo2_ && d2 <= trackHi2_) s = 2;                // the track
  if (key >= 0) {
    const float k2 = sq(sx - l_.keyX[key]) + sq(sy - l_.keyY[key]);
    if (k2 <= gap2_) s = 1;   // the white gap around the key
    if (k2 <= disc2_) s = 2;  // the key
  }
  return s;
}

Paint Raster::pixel(const int x, const int y) const {
  const float cx = x + 0.5f, cy = y + 0.5f;
  int key = -1;
  for (int k = 0; k < kKeyCount; ++k)
    if (std::fabs(cx - l_.keyX[k]) <= reach_ && std::fabs(cy - l_.keyY[k]) <= reach_) key = k;
  const float d2 = sq(cx - l_.pivotX) + sq(cy - l_.pivotY);
  bool boundary = false;
  for (int i = 0; i < 5 && !boundary; ++i) boundary = d2 > near_[i][0] && d2 < near_[i][1];
  if (key >= 0 && !boundary) {
    const float k2 = sq(cx - l_.keyX[key]) + sq(cy - l_.keyY[key]);
    boundary = (k2 > near_[5][0] && k2 < near_[5][1]) || (k2 > near_[6][0] && k2 < near_[6][1]);
  }
  if (!boundary) {
    const uint8_t s = paintAt(cx, cy, key);
    return s == 2 ? Paint::Black : s == 1 ? Paint::White : Paint::Keep;
  }
  int black = 0, painted = 0;
  for (int j = 0; j < 4; ++j)
    for (int i = 0; i < 4; ++i) {
      const uint8_t s = paintAt(x + (i + 0.5f) / 4.0f, y + (j + 0.5f) / 4.0f, key);
      black += s == 2;
      painted += s != 0;
    }
  // The mockup's resolve(): black coverage >= 64/255 (4 of 16), else white when >= half is painted.
  if (black >= 4) return Paint::Black;
  if (painted >= 8) return Paint::White;
  return Paint::Keep;
}

Hit hitTest(const Layout& l, const int x, const int y, Item* item) {
  if (item) *item = Item::None;
  const float cx = x + 0.5f, cy = y + 0.5f;
  const float reach = l.s.disc / 2.0f + keyTouchSlop(l.s);
  for (int k = 0; k < kKeyCount; ++k) {
    if (sq(cx - l.keyX[k]) + sq(cy - l.keyY[k]) <= sq(reach)) {
      if (item) *item = static_cast<Item>(k);
      return Hit::Key;
    }
  }
  const Box pet{l.pet.x - l.s.petHalo, l.pet.y - l.s.petHalo, l.pet.w + 2 * l.s.petHalo,
                l.pet.h + 2 * l.s.petHalo};
  if (l.pet.w > 0 && pet.contains(x, y)) {
    if (item) *item = Item::Pet;
    return Hit::Pet;
  }
  const float d2 = sq(cx - l.pivotX) + sq(cy - l.pivotY);
  const float inner = l.s.rMid - l.s.line;
  if (x >= 0 && x < l.w && y >= 0 && y < l.h && d2 >= sq(inner) && d2 <= sq(static_cast<float>(l.rOut())))
    return Hit::Band;
  return Hit::Outside;
}

bool recognize(const int sx, const int sy, const int ex, const int ey, const uint32_t durationMs, const int screenW,
               const int screenH, const float backEdgeFrac, Hand* hand, const SwipeRule& rule) {
  if (screenW <= 0 || screenH <= 0 || durationMs > rule.maxMs) return false;
  const int dx = ex - sx, dy = ey - sy;
  const int adx = std::abs(dx);
  if (dy <= 0) return false;
  Hand h;
  // The pull to the bottom: from the outer band of either side to the bottom band, far enough down, at any angle. The
  // side it starts on is the hand.
  const bool fromRight = sx >= screenW - rule.pullSideFrac * screenW;
  const bool fromLeft = sx <= rule.pullSideFrac * screenW;
  const bool pulled = (fromRight || fromLeft) && ey >= screenH - rule.pullBottomFrac * screenH &&
                      dy >= rule.pullMinDy * screenH;
  if (pulled) {
    h = fromRight ? Hand::Right : Hand::Left;
  } else {
    // The arc: toward the other side and down, inside the hand's angle window.
    if (dy < rule.minDy * screenH || adx < rule.minDx * screenW) return false;
    // Direction: the hand's window below the horizontal (toward the left = the right hand).
    const bool leftward = dx < 0;
    const float lo = leftward ? rule.minDeg : rule.leftMinDeg, hi = leftward ? rule.maxDeg : rule.leftMaxDeg;
    if (dy < adx * std::tan(lo * kDegToRad) || dy > adx * std::tan(hi * kDegToRad)) return false;
    if (leftward) {
      if (sx < screenW - rule.sideFrac * screenW) return false;  // right hand: from the right side
      h = Hand::Right;
    } else {
      if (sx > rule.sideFrac * screenW) return false;  // left hand: from the left side
      h = Hand::Left;
    }
  }
  // The edge gestures keep every swipe they take (freeink-sdk edgeSwipe, same arithmetic): the top-edge pull-down
  // (control center / reader menu) and the left-edge Back (the page's band).
  if (sy <= static_cast<int>(screenH * kEdgeTopBottomFrac) && dy > adx) return false;
  const float back = backEdgeFrac < 0.0f ? kEdgeSideFrac : backEdgeFrac;
  if (sx <= static_cast<int>(screenW * back) && dx > 0 && adx > dy) return false;
  if (hand) *hand = h;
  return true;
}

Action Machine::press(const uint8_t key) {
  held_ |= key;
  if (!armed_) return Action::None;
  if (held_ != (kUp | kDown)) return Action::None;
  chorded_ = true;
  if (highlight_ < 0) {  // opened by touch: the chord starts key mode
    highlight_ = 0;
    return Action::Redraw;
  }
  return activate(static_cast<Item>(highlight_));
}

Action Machine::release(const uint8_t key, const int step) {
  const bool wasDown = (held_ & key) != 0;
  held_ &= static_cast<uint8_t>(~key);
  const bool chorded = chorded_;
  if (!held_) chorded_ = false;
  if (!armed_ || !wasDown || chorded) return Action::None;
  highlight_ = static_cast<int8_t>(highlight_ < 0 ? (step > 0 ? 0 : kItemCount - 1)
                                                  : (highlight_ + step + kItemCount) % kItemCount);
  return Action::Redraw;
}

Action Machine::tap(const Layout& l, const int x, const int y) {
  Item item = Item::None;
  switch (hitTest(l, x, y, &item)) {
    case Hit::Key:
    case Hit::Pet:  // 团子 = AI chat (ActivityManager maps Item::Pet to it)
      return activate(item);
    case Hit::Band:
      return Action::None;
    case Hit::Outside:
    default:
      return Action::Close;
  }
}

}  // namespace arcmenu
