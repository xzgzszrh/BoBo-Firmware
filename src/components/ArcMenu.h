#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

// The thumb-arc quick menu (approved mockup: variant G
// of the design round): a white band around the bottom corner on the holding side, three black round keys on a thin
// track (AI chat, capsule, full refresh) and 团子 inside the track.
//
// This header is the pure part - geometry, the raster rule of the band, the swipe that opens the menu, the Up+Down
// chord and the menu's input state machine. No renderer, no input manager, no allocation: the same on every board
// (3.97" 480x800, 4.7" 684x1216 and the SiFli port) and tested on the host (test/arc_menu_host).
// ArcMenuActivity (activities/util) draws it and feeds it input; ActivityManager opens it.
namespace arcmenu {

enum class Hand : uint8_t { Right = 0, Left = 1 };  // CrossPointSettings::arcMenuHand: 0 右手, 1 左手

// What the menu offers, top to bottom along the track, then 团子 (key-mode highlight order).
enum class Item : int8_t { None = -1, Ai = 0, Capsule = 1, Refresh = 2, Pet = 3 };
inline constexpr int kKeyCount = 3;
inline constexpr int kItemCount = 4;  // the keys + 团子

// One screen density's numbers (arcmenu.py SPEC, (s3, plus)). The SiFli port uses the 4.7" logical geometry.
struct Spec {
  int16_t rMid;       // track radius through the key centres
  int16_t band;       // band width: the white band is rMid .. rMid + band / 2
  int16_t disc;       // round key diameter
  int16_t edge;       // the band's black outer edge
  int16_t line;       // track line width; the white gap around a key is 2 x line
  int16_t brand;      // brand::icon box (24-unit grid) for the AI / capsule glyphs
  int16_t refreshPx;  // the control center's refresh-cw bitmap edge
  int16_t petScale;   // 团子 sprite: whole-number scale
  int16_t petHalo;    // and its white halo around the opaque mask
};
inline constexpr Spec kSpecS3{304, 104, 72, 3, 2, 34, 30, 3, 3};
inline constexpr Spec kSpecPlus{436, 140, 96, 3, 3, 44, 40, 4, 4};

// Degrees from the side edge toward the bottom edge, top to bottom (Ai, Capsule, Refresh).
inline constexpr float kKeyDegrees[kKeyCount] = {22.5f, 45.0f, 67.5f};
// 团子's centre: on the diagonal, this fraction of (rMid - disc / 2) from the corner on both axes.
inline constexpr float kPetFraction = 0.40f;
// A tap this far outside a key's disc still counts as that key (the white gap around it).
inline int keyTouchSlop(const Spec& s) { return 2 * s.line + s.edge; }

struct Box {
  int x = 0, y = 0, w = 0, h = 0;
  bool contains(int px, int py) const { return w > 0 && px >= x && px < x + w && py >= y && py < y + h; }
};

struct Layout {
  Spec s{};
  Hand hand = Hand::Right;
  int w = 0, h = 0;            // logical screen
  int pivotX = 0, pivotY = 0;  // the bottom corner on the holding side
  float keyX[kKeyCount] = {}, keyY[kKeyCount] = {};
  float petX = 0, petY = 0;
  Box pet;    // 团子's drawn sprite box (without its halo); empty until the caller knows the sprite size
  Box bounds; // everything the menu draws, clipped to the screen: the region saved on open and refreshed
  int rOut() const { return s.rMid + s.band / 2; }
};

// petW / petH: the sprite's drawn size (its art pixels x petScale); 0 = not known (no pet box). originX: the left
// edge of the area (the settings page's picture draws a scaled menu in a frame: area = the frame).
Layout layout(const Spec& s, Hand hand, int screenW, int screenH, int petW = 0, int petH = 0, int originX = 0);

// ---- drawing: the band, its edge, the track and the keys' discs ------------------------------------------------
// The mockup's VectorLayer rule, analytically: each pixel is 4 x 4 subpixels sampled at their centres (VectorLayer
// erodes its Pillow polygons by EDGE_BIAS exactly so that this is what it computes); the shapes are painted in the
// mockup's order (black band, white inside the edge, black track, per key a white gap then the black disc); a pixel
// is black when >= 4 of its 16 subpixels are black (ink_threshold 64/255), else white when >= 8 are painted at all,
// else the page shows through. Pixels far from every edge are decided by their centre alone.
enum class Paint : uint8_t { Keep = 0, White = 1, Black = 2 };

class Raster {
 public:
  explicit Raster(const Layout& l);
  Paint pixel(int x, int y) const;
  // Row `y` from x0 (inclusive) to x1 (exclusive) as runs: run(x, len, paint) for every White / Black run. Only the
  // annulus that can paint is looked at - rMid minus the keys' reach .. rOut + 1 around the pivot, one interval per
  // row on the holding side; everything else is Keep (the page inside the track). In it, only the pixels in some
  // circle's sampling window (radius +-0.6, nearRanges) need pixel(); between them no boundary crosses the row, so
  // one pixel() decides the whole stretch. Same output as pixel() everywhere (host test: testRowEqualsPixels).
  template <typename Run>
  void row(int y, int x0, int x1, Run&& run) const {
    const float dy = y + 0.5f - l_.pivotY, dy2 = dy * dy;
    if (dy2 > rHi2_) return;
    const float wOut = std::sqrt(rHi2_ - dy2), wIn = dy2 < rLo2_ ? std::sqrt(rLo2_ - dy2) : 0.0f;
    const bool left = l_.hand == Hand::Left;
    const float lo = left ? l_.pivotX + wIn : l_.pivotX - wOut, hi = left ? l_.pivotX + wOut : l_.pivotX - wIn;
    x0 = std::max(x0, static_cast<int>(std::floor(lo)) - 1);
    x1 = std::min(x1, static_cast<int>(std::ceil(hi)) + 1);
    if (x1 <= x0) return;
    int na[kMaxNear], nb[kMaxNear];
    const int n = nearRanges(y, x0, x1, na, nb);
    int start = x0, len = 0;
    Paint cur = Paint::Keep;
    const auto put = [&](const int x, const int w, const Paint p) {
      if (w <= 0) return;
      if (p == cur && x == start + len) {
        len += w;
        return;
      }
      if (cur != Paint::Keep && len > 0) run(start, len, cur);
      cur = p;
      start = x;
      len = w;
    };
    int x = x0;
    if (n < 0) {
      for (; x < x1; ++x) put(x, 1, pixel(x, y));  // more windows than kMaxNear (never on the two screens)
    } else {
      for (int i = 0; i < n; ++i) {
        if (x < na[i]) {
          put(x, na[i] - x, pixel(x, y));
          x = na[i];
        }
        for (; x < nb[i]; ++x) put(x, 1, pixel(x, y));
      }
      if (x < x1) put(x, x1 - x, pixel(x, y));
    }
    if (cur != Paint::Keep && len > 0) run(start, len, cur);
  }

 private:
  uint8_t paintAt(float sx, float sy, int key) const;
  // Row y's pixels (within [x0, x1)) whose centre lies in a circle's sampling window, as sorted, merged [a, b)
  // ranges with one pixel of margin; -1 when there would be more than kMaxNear (5 pivot + 2 x 3 key circles, two
  // sides each: at most 22).
  static constexpr int kMaxNear = 24;
  int nearRanges(int y, int x0, int x1, int* a, int* b) const;
  const Layout& l_;
  // Squared radii: around the pivot (band inner = track centre, edge, outer, track lo / hi) and around a key (gap,
  // disc); near_[i] = the squared window (r - 0.6)^2 .. (r + 0.6)^2 in which a pixel needs its 16 subpixels.
  float rMid2_, rEdge2_, rOut2_, trackLo2_, trackHi2_, gap2_, disc2_, reach_;
  float rLo2_, rHi2_;  // the annulus row() samples (squared)
  float radius_[7];    // the same radii, not squared (nearRanges)
  float near_[7][2];
};

// ---- hit testing ------------------------------------------------------------------------------------------------
enum class Hit : uint8_t { Outside, Band, Key, Pet };
// Keys win over 团子, 团子 over the band; Band = inside the band or the track's quarter disc but on nothing.
Hit hitTest(const Layout& l, int x, int y, Item* item);

// ---- the swipe that opens the menu ------------------------------------------------------------------------------
// An arc from the upper part of the holding side toward the opposite bottom: right hand from the right side toward
// the bottom left, left hand mirrored. The direction alone decides the hand (no setting for swipes).
struct SwipeRule {
  float sideFrac = 0.30f;  // starts within this fraction of the width from the holding side
  float minDx = 0.25f;     // |dx| >= minDx x width, toward the other side
  float minDy = 0.12f;     // dy >= minDy x height, downward
  // The overall direction, degrees below the horizontal. Right hand: the user's proposal. Left hand: its own,
  // steeper window, wholly above 45 deg - the SDK's Back takes every left-to-right swipe from the left 25 % that is
  // flatter than 45 deg, and Back keeps priority (numbers from the host-test grid,
  // test/arc_menu_host).
  float minDeg = 25.0f;
  float maxDeg = 75.0f;
  float leftMinDeg = 47.0f;  // grid (--sweep-left): 45.5..47 open the most left arcs, 48 already loses 41 %
  float leftMaxDeg = 75.0f;  // 72..80 open the same arcs; 75 keeps the right hand's near-vertical guarantee
  uint32_t maxMs = 800;    // contact duration (the touch SDKs report swipes up to 700 ms anyway)
  // The pull to the bottom (user 12-03: "the core is whether it is pulled all the way down, not the angle"): a swipe
  // that starts close to the holding edge and ends at the bottom opens the menu at any angle - a pull hugging the edge
  // moves too little sideways and too steeply for the arc window above, and was lost. The narrow start band leaves the
  // rest of the width to the pages' own vertical swipes (list paging).
  float pullSideFrac = 0.18f;   // starts within this fraction of the width from the holding side
  float pullBottomFrac = 0.12f; // ends within this fraction of the height from the bottom
  float pullMinDy = 0.35f;      // dy >= pullMinDy x height, downward
};
inline constexpr SwipeRule kSwipe{};
// The SDK's edge-gesture bands (freeink-sdk FreeInkUICore.h edgeSwipe, copied: the host test checks the copy
// against the SDK). A swipe that is one of these stays that gesture: the menu never takes it.
inline constexpr float kEdgeSideFrac = 0.25f;       // EDGE_SWIPE_SIDE_FRAC (Back, unless the page narrows it)
inline constexpr float kEdgeTopBottomFrac = 0.14f;  // EDGE_SWIPE_TOP_BOTTOM_FRAC (control center, reader menu)
// backEdgeFrac: the current page's Back band (Activity::backEdgeFraction(), negative = kEdgeSideFrac).
bool recognize(int sx, int sy, int ex, int ey, uint32_t durationMs, int screenW, int screenH, float backEdgeFrac,
               Hand* hand, const SwipeRule& rule = kSwipe);

// ---- Up + Down together -----------------------------------------------------------------------------------------
inline constexpr uint32_t kChordMs = 150;
// One input frame: a press edge of Up or Down while both are down, the first pressed at most kChordMs before.
// heldMs = how long the first of the held keys has been down (the input layer's chord clock).
inline bool chord(bool upEdge, bool downEdge, bool upDown, bool downDown, uint32_t heldMs) {
  return (upEdge || downEdge) && upDown && downDown && heldMs <= kChordMs;
}

// ---- the menu's input state machine -----------------------------------------------------------------------------
enum class Action : uint8_t { None, Redraw, Close, Activate };

class Machine {
 public:
  // byKeys: opened with the Up+Down chord - key mode from the start (the highlight on AI chat), and key input
  // waits until every key of the opening chord is up (keysIdle()).
  explicit Machine(bool byKeys) : highlight_(byKeys ? 0 : -1), armed_(!byKeys) {}

  Action tap(const Layout& l, int x, int y);
  // Up / Down edges. A single key moves the highlight when it is released; both down = the chord = activate
  // (opens key mode first when the menu was opened by touch).
  Action upPressed() { return press(kUp); }
  Action downPressed() { return press(kDown); }
  Action upReleased() { return release(kUp, -1); }
  Action downReleased() { return release(kDown, +1); }
  Action back() { return Action::Close; }           // Back key, back swipe
  Action otherKey() { return armed_ ? Action::Close : Action::None; }  // any other key
  void keysIdle() { armed_ = true; }                 // no key is down

  Item chosen() const { return chosen_; }
  int highlight() const { return highlight_; }       // -1: none (touch mode)
  bool armed() const { return armed_; }

 private:
  static constexpr uint8_t kUp = 1, kDown = 2;
  Action press(uint8_t key);
  Action release(uint8_t key, int step);
  Action activate(Item item) {
    chosen_ = item;
    return Action::Activate;
  }
  int8_t highlight_;
  bool armed_;
  uint8_t held_ = 0;      // kUp | kDown currently down (seen by this machine)
  bool chorded_ = false;  // the keys down now made a chord: their releases do not move the highlight
  Item chosen_ = Item::None;
};

}  // namespace arcmenu
