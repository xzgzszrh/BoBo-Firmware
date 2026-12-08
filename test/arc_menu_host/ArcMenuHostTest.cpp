// Host test of the thumb-arc quick menu's pure part (src/components/ArcMenu.h):
//   - the swipe recognizer fires on thumb arcs from either side and NEVER on the existing gestures: page-turn and
//     horizontal swipes (within 20 deg of horizontal), vertical scrolls (within 10 deg of vertical), every upward
//     swipe (Home, the reader menu's swipe up, list scrolls), and every swipe the SDK's own edge classifier
//     (freeink-sdk FreeInkUICore.h freeink::ui::edgeSwipe - not a copy) calls Back (default and light-app bands) or
//     the top-edge pull-down (control center / reader menu); over-long contacts never fire
//   - the Up+Down chord predicate and, on the SiFli key map (bobo-hal EventFrame, KEY2's hold = the AI key), that
//     Up+Down together is a chord of Up and Down in either order and never becomes Confirm, while KEY2 alone keeps
//     its click (Up) and its hold (Confirm = the capsule)
//   - the menu's state machine (taps, Back, other keys, key mode)
//   - the layout numbers against the approved mockup (arc-*-G[-left].layout.json, printed by --dump and checked by
//     compare_mockup.py) and, with --dump <dir>, PGM renders of the band raster + 团子 (PetArt::drawCentered) for
//     the pixel comparison with the mockup PNGs.
// Build/run: test/arc_menu_host/run.sh
#include <FreeInkUICore.h>
#include <GfxRenderer.h>
#include <bobo/input.h>
#include <bobo/input_frame.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "components/ArcMenu.h"
#include "pet/PetArt.h"

using namespace arcmenu;

static int failures = 0;
static int checks = 0;
#define CHECK(c)                                               \
  do {                                                         \
    ++checks;                                                  \
    if (!(c)) {                                                \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
      ++failures;                                              \
    }                                                          \
  } while (0)

struct Screen {
  const char* name;
  int w, h;
  int sdkSwipeMinPx;  // freeink-sdk InputManager TOUCH_SWIPE_MIN_PX (native px; the panels are ~1:1 with logical)
  Spec spec;
};
static const Screen kScreens[] = {{"s3", 480, 800, 60, kSpecS3}, {"plus", 684, 1216, 76, kSpecPlus}};
constexpr float kPi = 3.14159265358979f;

// ---------------------------------------------------------------------------------------------------------------
// The recognizer.

static bool onScreen(const Screen& s, int x, int y) { return x >= 0 && x < s.w && y >= 0 && y < s.h; }

// Thumb arcs: the thumb's tip on a circle of radius r around the holding-side bottom corner, from a0 to a1 degrees
// (0 = straight up the side edge, 90 = along the bottom edge).
static void arcEnds(const Screen& s, bool left, float r, float a0, float a1, int* sx, int* sy, int* ex, int* ey) {
  const float px = left ? 0.0f : static_cast<float>(s.w), py = static_cast<float>(s.h), side = left ? 1.0f : -1.0f;
  *sx = static_cast<int>(std::lround(px + side * r * std::sin(a0 * kPi / 180)));
  *sy = static_cast<int>(std::lround(py - r * std::cos(a0 * kPi / 180)));
  *ex = static_cast<int>(std::lround(px + side * r * std::sin(a1 * kPi / 180)));
  *ey = static_cast<int>(std::lround(py - r * std::cos(a1 * kPi / 180)));
}

static void testArcSwipes() {
  for (const Screen& s : kScreens) {
    int tried = 0, fired = 0, wrongHand = 0, core[2] = {}, coreFired[2] = {}, coreBack[2] = {}, coreWrong = 0;
    int steep[2] = {}, steepFired[2] = {}, backFired = 0;
    for (int left = 0; left < 2; ++left)
      for (float rf : {0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f})
        for (float a0 = 0; a0 <= 40.1f; a0 += 5)
          for (float a1 = a0 + 20; a1 <= 90.1f; a1 += 5) {
            int sx, sy, ex, ey;
            arcEnds(s, left, rf * s.w, a0, a1, &sx, &sy, &ex, &ey);
            if (!onScreen(s, sx, sy) || !onScreen(s, ex, ey)) continue;
            ++tried;
            Hand h = Hand::Right;
            const bool ok = recognize(sx, sy, ex, ey, 350, s.w, s.h, -1.0f, &h);
            fired += ok;
            if (ok && h != (left ? Hand::Left : Hand::Right)) ++wrongHand;
            // The core of the thumb's sweep: radius >= 0.6 W, from <= 15 deg to >= 55 deg. Right hand: every one
            // opens the menu. Left hand: Back keeps its swipes (left 25 %, flatter than 45 deg) and the left window
            // starts at 47 deg, so a left arc opens the menu only when it is steep (its chord, (a0 + a1) / 2).
            const bool sdkBack = freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Left, sx, sy, ex, ey, s.w, s.h);
            backFired += ok && sdkBack;
            if (rf >= 0.6f && a0 <= 15.0f && a1 >= 55.0f) {
              const bool sdkTop = freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Top, sx, sy, ex, ey, s.w, s.h);
              ++core[left];
              coreFired[left] += ok;
              coreBack[left] += sdkBack;
              if (!left && ok == (sdkBack || sdkTop)) ++coreWrong;
            }
            if ((a0 + a1) / 2 >= 45.0f) {
              ++steep[left];
              steepFired[left] += ok;
            }
          }
    std::printf("arc swipes %s: %d of %d plausible thumb arcs fire; core sweep: right %d of %d, left %d of %d (%d "
                "are the SDK's Back swipe); steep (chord >= 45 deg): right %d of %d, left %d of %d; wrong hand %d\n",
                s.name, fired, tried, coreFired[0], core[0], coreFired[1], core[1], coreBack[1], steepFired[0],
                steep[0], steepFired[1], steep[1], wrongHand);
    CHECK(wrongHand == 0 && backFired == 0);
    CHECK(core[0] > 0 && coreFired[0] == core[0] && coreBack[0] == 0 && coreWrong == 0);  // right: every core arc
    CHECK(coreFired[1] > 0 && steepFired[1] > 0);  // left: some (the steep ones)
    // Too slow: never (the SDKs stop reporting swipes at 700 ms anyway).
    int sx, sy, ex, ey;
    arcEnds(s, false, 0.8f * s.w, 8, 65, &sx, &sy, &ex, &ey);
    Hand h;
    CHECK(recognize(sx, sy, ex, ey, 800, s.w, s.h, -1.0f, &h));
    CHECK(!recognize(sx, sy, ex, ey, 801, s.w, s.h, -1.0f, &h));
  }
}

// The pull to the bottom by its definition (ArcMenu.h SwipeRule pull*), less the top-edge pull-down's swipes: from
// either side's outer band, ending in the bottom band, far enough down.
static bool isPull(const Screen& s, int sx, int sy, int ex, int ey) {
  const bool side = sx <= kSwipe.pullSideFrac * s.w || sx >= s.w - kSwipe.pullSideFrac * s.w;
  return side && ey >= s.h - kSwipe.pullBottomFrac * s.h && ey - sy >= kSwipe.pullMinDy * s.h &&
         !(sy <= static_cast<int>(s.h * kEdgeTopBottomFrac) && ey - sy > std::abs(ex - sx));
}

// Every swipe of a family, endpoints on the screen, length >= the SDK's swipe threshold.
template <typename Fn>
static void forSwipes(const Screen& s, float degFrom, float degTo, Fn&& fn) {
  const int step = s.w / 24;
  for (int sx = 0; sx < s.w; sx += step)
    for (int sy = 0; sy < s.h; sy += step)
      for (float len : {static_cast<float>(s.sdkSwipeMinPx), 0.15f * s.w, 0.25f * s.w, 0.4f * s.w, 0.6f * s.w,
                        0.9f * s.w, 0.5f * s.h, 0.9f * s.h})
        for (float deg = degFrom; deg <= degTo + 0.01f; deg += 1.0f) {
          const int ex = sx + static_cast<int>(std::lround(len * std::cos(deg * kPi / 180)));
          const int ey = sy + static_cast<int>(std::lround(len * std::sin(deg * kPi / 180)));
          if (!onScreen(s, ex, ey)) continue;
          fn(sx, sy, ex, ey);
        }
}

static void testExistingGesturesNeverFire() {
  for (const Screen& s : kScreens) {
    Hand h;
    long n = 0, bad = 0;
    auto none = [&](int sx, int sy, int ex, int ey) {
      ++n;
      if (recognize(sx, sy, ex, ey, 300, s.w, s.h, -1.0f, &h)) ++bad;
    };
    // Page turns / horizontal swipes (reader, shelf, carousel, percent picker...): within 24 deg of horizontal
    // (the recognizer's minimum is 25), both directions (y down: positive degrees go down).
    forSwipes(s, -24, 24, none);
    forSwipes(s, 156, 204, none);
    const long pageTurns = n, pageBad = bad;
    // Vertical scrolls (lists, store, moments, reader toolbar lists): within 14 deg of vertical (the maximum is
    // 75 below the horizontal), down and up. A downward one that is a pull to the bottom (isPull) opens the menu by
    // design (user 12-03) and is counted on its own: every one of those fires, no other scroll does.
    n = bad = 0;
    long pulls = 0, pullsFired = 0;
    forSwipes(s, 76, 104, [&](int sx, int sy, int ex, int ey) {
      if (!isPull(s, sx, sy, ex, ey)) return none(sx, sy, ex, ey);
      ++pulls;
      pullsFired += recognize(sx, sy, ex, ey, 300, s.w, s.h, -1.0f, &h);
    });
    forSwipes(s, 256, 284, none);
    const long scrolls = n, scrollBad = bad;
    // Every upward swipe: Home (bottom-edge up), the reader menu's swipe up, the control center's close, scrolls.
    n = bad = 0;
    forSwipes(s, 181, 359, none);
    const long ups = n, upBad = bad;
    std::printf("never fires %s: page turns %ld/%ld, vertical scrolls %ld/%ld, upward swipes %ld/%ld (fired/tried); "
                "the scrolls that are a pull to the bottom: %ld/%ld fire\n",
                s.name, pageBad, pageTurns, scrollBad, scrolls, upBad, ups, pullsFired, pulls);
    CHECK(pageBad == 0 && scrollBad == 0 && upBad == 0);
    CHECK(pulls > 0 && pullsFired == pulls);

    // The SDK's edge gestures, by the SDK's own classifier, over every direction: Back (system band 25 %, light
    // apps 5 %) and the top-edge pull-down. Also counts what the arc region takes from the old dominant-axis
    // directions (freeink::ui::swipeDirection).
    long back = 0, backBad = 0, top = 0, topBad = 0, bottom = 0, bottomBad = 0, arcs = 0, wasLeft = 0,
         wasRight = 0, wasDown = 0, allLeft = 0, allRight = 0, allDown = 0;
    for (float frac : {-1.0f, 0.05f}) {
      forSwipes(s, 0, 359, [&](int sx, int sy, int ex, int ey) {
        const bool fired = recognize(sx, sy, ex, ey, 300, s.w, s.h, frac, &h);
        if (freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Left, sx, sy, ex, ey, s.w, s.h, frac)) {
          ++back;
          backBad += fired;
        }
        if (freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Top, sx, sy, ex, ey, s.w, s.h)) {
          ++top;
          topBad += fired;
        }
        // Bottom edge up: Home (no Home key) and the reader menu's swipe up (Home key boards).
        if (freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Bottom, sx, sy, ex, ey, s.w, s.h)) {
          ++bottom;
          bottomBad += fired;
        }
        if (frac < 0) {
          const auto d = freeink::ui::swipeDirection(sx, sy, ex, ey);
          allLeft += d == freeink::ui::SwipeDir::Left;
          allRight += d == freeink::ui::SwipeDir::Right;
          allDown += d == freeink::ui::SwipeDir::Down;
          if (fired) {
            ++arcs;
            wasLeft += d == freeink::ui::SwipeDir::Left;
            wasRight += d == freeink::ui::SwipeDir::Right;
            wasDown += d == freeink::ui::SwipeDir::Down;
          }
        }
      });
    }
    std::printf("never fires %s: SDK Back %ld/%ld, SDK top-edge pull-down %ld/%ld, SDK bottom-edge up (Home, reader "
                "menu) %ld/%ld\n",
                s.name, backBad, back, topBad, top, bottomBad, bottom);
    // What the arc takes from the screens' own dominant-axis swipes (MappedInputManager::wasSwipe): the price of
    // the proposed recognizer.
    std::printf("cost %s: the arc takes %ld grid swipes: Left %ld of %ld (%.1f%%), Right %ld of %ld (%.1f%%), Down %ld "
                "of %ld (%.1f%%)\n",
                s.name, arcs, wasLeft, allLeft, 100.0 * wasLeft / allLeft, wasRight, allRight,
                100.0 * wasRight / allRight, wasDown, allDown, 100.0 * wasDown / allDown);
    CHECK(back > 0 && top > 0 && bottom > 0 && backBad == 0 && topBad == 0 && bottomBad == 0);
    // The left window itself shares no swipe with the SDK's Back (before the recognizer's Back exclusion).
    long leftOverlap = 0;
    const float tlo = std::tan(kSwipe.leftMinDeg * kPi / 180), thi = std::tan(kSwipe.leftMaxDeg * kPi / 180);
    forSwipes(s, 0, 359, [&](int sx, int sy, int ex, int ey) {
      const int dx = ex - sx, dy = ey - sy;
      if (dx > 0 && dy >= dx * tlo && dy <= dx * thi &&
          freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Left, sx, sy, ex, ey, s.w, s.h))
        ++leftOverlap;
    });
    std::printf("left window %.0f..%.0f deg %s: shares %ld grid swipes with the SDK's Back\n", kSwipe.leftMinDeg,
                kSwipe.leftMaxDeg, s.name, leftOverlap);
    CHECK(leftOverlap == 0);
    CHECK(arcs == wasLeft + wasRight + wasDown);  // never an Up swipe
  }
}

static void testRecognizerRules() {
  const Screen& s = kScreens[0];  // 480 x 800
  Hand h = Hand::Left;
  // From the right 30 %, 0.25 W left, 0.12 H down, 25..75 deg.
  CHECK(recognize(400, 300, 400 - 200, 300 + 200, 300, s.w, s.h, -1, &h) && h == Hand::Right);
  CHECK(!recognize(300, 300, 100, 500, 300, s.w, s.h, -1, &h));  // starts mid-screen
  CHECK(!recognize(400, 300, 300, 400, 300, s.w, s.h, -1, &h));  // 100 px left < 0.25 W
  CHECK(!recognize(470, 300, 200, 380, 300, s.w, s.h, -1, &h));  // 80 px down < 0.12 H... and 16 deg
  CHECK(!recognize(470, 300, 200, 390, 300, s.w, s.h, -1, &h));  // 18.4 deg: too flat
  CHECK(!recognize(470, 100, 340, 700, 300, s.w, s.h, -1, &h));  // 77.8 deg: too steep (top band too)
  CHECK(recognize(470, 300, 340, 700, 300, s.w, s.h, -1, &h));   // 72 deg, below the top band
  // The left hand has its own window, 47..75 deg: steeper than any swipe the SDK calls Back (flatter than 45).
  CHECK(!recognize(130, 300, 330, 500, 300, s.w, s.h, -1, &h));                    // 45 deg: neither
  CHECK(!recognize(130, 300, 330, 512, 300, s.w, s.h, -1, &h));                    // 46.7 deg: below 47
  CHECK(recognize(130, 300, 330, 516, 300, s.w, s.h, -1, &h) && h == Hand::Left);  // 47.2 deg
  CHECK(!recognize(60, 300, 330, 450, 300, s.w, s.h, -1, &h));                     // 29 deg, Back
  CHECK(!recognize(60, 300, 330, 450, 300, s.w, s.h, 0.05f, &h));                  // 29 deg: not in the left window
  CHECK(recognize(60, 300, 260, 560, 300, s.w, s.h, -1, &h) && h == Hand::Left);   // 52 deg
  CHECK(recognize(20, 200, 150, 650, 300, s.w, s.h, -1, &h) && h == Hand::Left);   // 73.9 deg
  CHECK(!recognize(20, 100, 140, 600, 300, s.w, s.h, -1, &h));                     // 76.5 deg: too steep
  // The right hand is unchanged: 25..75 deg.
  CHECK(recognize(470, 300, 200, 430, 300, s.w, s.h, -1, &h) && h == Hand::Right);  // 25.7 deg
  // The top-edge pull-down keeps its steep swipes; a flatter one from the top band is the arc.
  CHECK(!recognize(470, 50, 300, 400, 300, s.w, s.h, -1, &h));  // 64 deg from the top 14 %
  CHECK(recognize(470, 50, 200, 200, 300, s.w, s.h, -1, &h));    // 29 deg
  // The pull to the bottom (user 12-03: "pulled all the way down, not the angle"): from the outer 18 % of either side
  // (86 px here), ending in the bottom 12 % (from y 704), >= 0.35 H (280 px) down - at any angle, hugging the edge
  // included. The side it starts on is the hand.
  CHECK(recognize(470, 300, 470, 790, 300, s.w, s.h, -1, &h) && h == Hand::Right);  // straight down the right edge
  CHECK(recognize(475, 400, 479, 760, 300, s.w, s.h, -1, &h) && h == Hand::Right);  // drifting out to the edge
  CHECK(recognize(420, 300, 300, 780, 300, s.w, s.h, -1, &h) && h == Hand::Right);  // 76 deg: steeper than the arc
  CHECK(recognize(10, 300, 12, 790, 300, s.w, s.h, -1, &h) && h == Hand::Left);     // straight down the left edge
  CHECK(recognize(60, 250, 200, 780, 300, s.w, s.h, -1, &h) && h == Hand::Left);    // 75 deg from the left band
  CHECK(!recognize(470, 300, 470, 650, 300, s.w, s.h, -1, &h));  // stops above the bottom band
  CHECK(!recognize(470, 550, 470, 790, 300, s.w, s.h, -1, &h));  // 240 px < 0.35 H
  CHECK(!recognize(240, 300, 240, 790, 300, s.w, s.h, -1, &h));  // mid-screen: a list scroll
  CHECK(!recognize(380, 300, 380, 790, 300, s.w, s.h, -1, &h));  // 100 px from the edge: outside the band
  CHECK(!recognize(470, 60, 470, 790, 300, s.w, s.h, -1, &h));   // from the top band: the top-edge pull-down
  CHECK(!recognize(470, 300, 470, 790, 801, s.w, s.h, -1, &h));  // too slow
  CHECK(!recognize(470, 790, 470, 300, 300, s.w, s.h, -1, &h));  // upward: never
}

// ---------------------------------------------------------------------------------------------------------------
// Up + Down.

static void testChordPredicate() {
  CHECK(chord(true, false, true, true, 0));
  CHECK(chord(false, true, true, true, 150));
  CHECK(!chord(false, true, true, true, 151));  // the first key down too long: a hold, then another key
  CHECK(!chord(false, false, true, true, 20));  // no new edge this frame
  CHECK(!chord(true, false, true, false, 20));  // one key
}

static bobo::input::Event key(bobo::input::Action a, uint8_t code, uint32_t t) {
  bobo::input::Event e;
  e.kind = bobo::input::Kind::Key;
  e.action = a;
  e.code = code;
  e.tMs = t;
  return e;
}

static void testSifliChord() {
  using namespace bobo::input;
  EventFrame f;
  EventFrame::Config c;
  c.caps.touch = true;
  f.configure(boardKeyMapSifliGyd7n6(c));
  auto chordNow = [&] {
    return chord(f.wasPressed(BTN_UP), f.wasPressed(BTN_DOWN), f.isPressed(BTN_UP), f.isPressed(BTN_DOWN),
                 f.getHeldTime());
  };
  // KEY2 then KEY3 60 ms later: Up (pressed since 1000) and Down in one pass, a chord.
  f.push(key(bobo::input::Action::Press, BTN_UP, 1000));
  f.latch(1010);
  CHECK(!f.wasAnyPressed() && !chordNow());
  f.push(key(bobo::input::Action::Press, BTN_DOWN, 1060));
  f.latch(1061);
  CHECK(f.wasPressed(BTN_UP) && f.wasPressed(BTN_DOWN) && f.isPressed(BTN_UP) && f.isPressed(BTN_DOWN));
  CHECK(f.getHeldTime() == 61 && chordNow());
  f.latch(1700);  // past KEY2's 500 ms: no AI key role while it is part of a chord
  CHECK(!f.isPressed(BTN_CONFIRM) && !f.wasPressed(BTN_CONFIRM));
  f.push(key(bobo::input::Action::Release, BTN_UP, 1800));
  f.latch(1801);
  CHECK(f.wasReleased(BTN_UP) && !f.wasPressed(BTN_UP) && !f.isPressed(BTN_CONFIRM));
  f.push(key(bobo::input::Action::Release, BTN_DOWN, 1850));
  f.latch(1851);
  CHECK(f.wasReleased(BTN_DOWN) && !f.wasAnyPressed());
  // KEY3 then KEY2: Down's press edge first (as before), Up joins as Up at once: a chord within 150 ms.
  f.push(key(bobo::input::Action::Press, BTN_DOWN, 3000));
  f.latch(3001);
  CHECK(f.wasPressed(BTN_DOWN) && !chordNow());
  f.push(key(bobo::input::Action::Press, BTN_UP, 3090));
  f.latch(3091);
  CHECK(f.wasPressed(BTN_UP) && f.isPressed(BTN_UP) && f.getHeldTime() == 91 && chordNow());
  f.latch(3700);
  CHECK(!f.isPressed(BTN_CONFIRM));
  f.push(key(bobo::input::Action::Release, BTN_DOWN, 3800));
  f.push(key(bobo::input::Action::Release, BTN_UP, 3810));
  f.latch(3811);
  f.latch(3812);
  CHECK(!f.isPressed(BTN_UP) && !f.isPressed(BTN_DOWN));
  // Unchanged: KEY2 alone - a click is Up on release, a hold is the AI key (the capsule) from 500 ms.
  f.push(key(bobo::input::Action::Press, BTN_UP, 5000));
  f.latch(5010);
  f.push(key(bobo::input::Action::Release, BTN_UP, 5120));
  f.latch(5121);
  CHECK(f.wasPressed(BTN_UP) && f.wasReleased(BTN_UP) && !f.wasPressed(BTN_CONFIRM));
  f.push(key(bobo::input::Action::Press, BTN_UP, 6000));
  f.latch(6400);
  CHECK(!f.isPressed(BTN_CONFIRM));
  f.latch(6500);
  CHECK(f.wasPressed(BTN_CONFIRM) && f.isPressed(BTN_CONFIRM) && !f.isPressed(BTN_UP));
  // ... and a key pressed after the decision does not undo it.
  f.push(key(bobo::input::Action::Press, BTN_DOWN, 6600));
  f.latch(6601);
  CHECK(f.isPressed(BTN_CONFIRM) && !f.isPressed(BTN_UP) && f.isPressed(BTN_DOWN));
  f.push(key(bobo::input::Action::Release, BTN_UP, 6700));
  f.push(key(bobo::input::Action::Release, BTN_DOWN, 6710));
  f.latch(6701);
  f.latch(6711);
  CHECK(!f.isPressed(BTN_CONFIRM) && !f.isPressed(BTN_DOWN));
}

// ---------------------------------------------------------------------------------------------------------------
// The menu's state machine.

static void testMachine() {
  const Layout l = layout(kSpecPlus, Hand::Right, 684, 1216, 188, 204);
  {
    Machine m(false);
    CHECK(m.highlight() < 0 && m.armed());
    CHECK(m.tap(l, 517, 813) == Action::Activate && m.chosen() == Item::Ai);
  }
  {
    Machine m(false);
    CHECK(m.tap(l, 376, 908) == Action::Activate && m.chosen() == Item::Capsule);
  }
  {
    Machine m(false);
    CHECK(m.tap(l, 281, 1049) == Action::Activate && m.chosen() == Item::Refresh);
  }
  {
    Machine m(false);  // 团子 = AI chat (Item::Pet, ActivityManager runs it as AI chat)
    CHECK(m.tap(l, 529, 1061) == Action::Activate && m.chosen() == Item::Pet);
  }
  {
    Machine m(false);  // the white band but no key: nothing; inside the track but on nothing / outside: close
    CHECK(m.tap(l, 684 - 1, 1216 - 480) == Action::None);
    CHECK(m.tap(l, 684 - 100, 1216 - 300) == Action::Close);
    CHECK(m.tap(l, 100, 100) == Action::Close);
    CHECK(m.back() == Action::Close);
    CHECK(m.otherKey() == Action::Close);
  }
  {
    // Key mode (opened with Up+Down): nothing counts until the keys of the chord are up; the highlight starts on
    // AI chat, Down / Up move it on release (wrapping through 团子), both together activate.
    Machine m(true);
    CHECK(!m.armed() && m.highlight() == 0);
    CHECK(m.downReleased() == Action::None && m.otherKey() == Action::None);
    m.keysIdle();
    CHECK(m.downPressed() == Action::None && m.downReleased() == Action::Redraw && m.highlight() == 1);
    CHECK(m.downPressed() == Action::None && m.downReleased() == Action::Redraw && m.highlight() == 2);
    CHECK(m.downPressed() == Action::None && m.downReleased() == Action::Redraw && m.highlight() == 3);
    CHECK(m.downPressed() == Action::None && m.downReleased() == Action::Redraw && m.highlight() == 0);
    CHECK(m.upPressed() == Action::None && m.upReleased() == Action::Redraw && m.highlight() == 3);
    CHECK(m.upPressed() == Action::None && m.upReleased() == Action::Redraw && m.highlight() == 2);
    CHECK(m.upPressed() == Action::None);
    CHECK(m.downPressed() == Action::Activate && m.chosen() == Item::Refresh);
    CHECK(m.upReleased() == Action::None && m.downReleased() == Action::None && m.highlight() == 2);
  }
  {
    // Opened by touch: Up+Down starts key mode (no activation yet); a single key also starts it.
    Machine m(false);
    CHECK(m.downPressed() == Action::None && m.upPressed() == Action::Redraw && m.highlight() == 0);
    CHECK(m.upReleased() == Action::None && m.downReleased() == Action::None);
    CHECK(m.downPressed() == Action::None && m.upPressed() == Action::Activate && m.chosen() == Item::Ai);
    Machine k(false);
    CHECK(k.upPressed() == Action::None && k.upReleased() == Action::Redraw && k.highlight() == 3);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Layout numbers and the renders for compare_mockup.py.

// The approved mockup's numbers (arc-<board>-G[-left].layout.json): key
// centres (rounded) and 团子's sprite box, from the firmware layout + the firmware sprite (PetSprites.h).
static void testLayoutAgainstMockup() {
  struct Want {
    int screen;
    bool left;
    int keys[kKeyCount][2];
    int pet[4];
  };
  static const Want kWant[] = {
      {0, false, {{364, 519}, {265, 585}, {199, 684}}, {302, 616, 141, 153}},
      {0, true, {{116, 519}, {215, 585}, {281, 684}}, {37, 616, 141, 153}},
      {1, false, {{517, 813}, {376, 908}, {281, 1049}}, {435, 959, 188, 204}},
      {1, true, {{167, 813}, {308, 908}, {403, 1049}}, {61, 959, 188, 204}},
  };
  for (const Want& w : kWant) {
    const Screen& s = kScreens[w.screen];
    pet::Pose pose;
    pose.face = pet::Face::Happy;
    const pet::ArtRect size = pet::activeArt().drawCentered(nullptr, pose, 0, 0, s.spec.petScale, s.spec.petHalo);
    const Layout l = layout(s.spec, w.left ? Hand::Left : Hand::Right, s.w, s.h, size.w, size.h);
    for (int k = 0; k < kKeyCount; ++k)
      CHECK(std::lround(l.keyX[k]) == w.keys[k][0] && std::lround(l.keyY[k]) == w.keys[k][1]);
    const pet::ArtRect drawn =
        pet::activeArt().drawCentered(nullptr, pose, l.petX, l.petY, s.spec.petScale, s.spec.petHalo);
    CHECK(drawn.x == w.pet[0] && drawn.y == w.pet[1] && drawn.w == w.pet[2] && drawn.h == w.pet[3]);
    CHECK(l.pet.x == drawn.x && l.pet.y == drawn.y && l.pet.w == drawn.w && l.pet.h == drawn.h);
    // The saved / refreshed box holds everything drawn: the band's corner square, the keys' highlight rings, the
    // pet's highlight frame.
    const Box& b = l.bounds;
    const int ring = s.spec.disc / 2 + 2 * s.spec.line + 2 * s.spec.edge;
    CHECK(b.x >= 0 && b.y >= 0 && b.x + b.w <= s.w && b.y + b.h <= s.h);
    CHECK(b.w >= l.rOut() && b.h >= l.rOut());
    for (int k = 0; k < kKeyCount; ++k)
      CHECK(l.keyX[k] - ring >= b.x && l.keyX[k] + ring <= b.x + b.w && l.keyY[k] - ring >= b.y);
    CHECK(l.pet.x - s.spec.petHalo - 2 >= b.x && l.pet.x + l.pet.w + s.spec.petHalo + 2 <= b.x + b.w &&
          l.pet.y - s.spec.petHalo - 2 >= b.y);
    std::printf("layout %s %s: keys and pet = mockup, box %d,%d %dx%d\n", s.name, w.left ? "left" : "right", b.x, b.y,
                b.w, b.h);
  }
}

// Raster::row samples only the annulus that can paint; it must give exactly what pixel() gives everywhere in the box.
static void testRowEqualsPixels() {
  for (const Screen& s : kScreens)
    for (int left = 0; left < 2; ++left) {
      const Layout l = layout(s.spec, left ? Hand::Left : Hand::Right, s.w, s.h, 188, 204);
      const Raster raster(l);
      long diff = 0, painted = 0;
      std::vector<uint8_t> line(static_cast<size_t>(s.w));
      for (int y = l.bounds.y; y < l.bounds.y + l.bounds.h; ++y) {
        std::fill(line.begin(), line.end(), static_cast<uint8_t>(Paint::Keep));
        raster.row(y, l.bounds.x, l.bounds.x + l.bounds.w, [&](int x, int len, Paint p) {
          for (int i = 0; i < len; ++i) line[static_cast<size_t>(x + i)] = static_cast<uint8_t>(p);
        });
        for (int x = l.bounds.x; x < l.bounds.x + l.bounds.w; ++x) {
          painted += line[static_cast<size_t>(x)] != static_cast<uint8_t>(Paint::Keep);
          diff += line[static_cast<size_t>(x)] != static_cast<uint8_t>(raster.pixel(x, y));
        }
      }
      std::printf("raster rows %s %s: %ld painted, %ld differ from per-pixel\n", s.name, left ? "left" : "right",
                  painted, diff);
      CHECK(painted > 0 && diff == 0);
    }
}

static void dump(const char* dir) {
  for (const Screen& s : kScreens)
    for (int left = 0; left < 2; ++left) {
      pet::Pose pose;
      pose.face = pet::Face::Happy;
      const pet::ArtRect box = pet::activeArt().drawCentered(nullptr, pose, 0, 0, s.spec.petScale, s.spec.petHalo);
      const Layout l = layout(s.spec, left ? Hand::Left : Hand::Right, s.w, s.h, box.w, box.h);
      GfxRenderer g(s.w, s.h);
      const Raster raster(l);
      for (int y = l.bounds.y; y < l.bounds.y + l.bounds.h; ++y)
        raster.row(y, l.bounds.x, l.bounds.x + l.bounds.w,
                   [&](int x, int len, Paint p) { g.fillRect(x, y, len, 1, p == Paint::Black); });
      const pet::ArtRect drawn = pet::activeArt().drawCentered(&g, pose, l.petX, l.petY, s.spec.petScale, s.spec.petHalo);
      const std::string name = std::string("arc-") + s.name + "-G" + (left ? "-left" : "");
      // The layout, as the mockup's .layout.json gives it.
      std::printf("LAYOUT %s keys", name.c_str());
      for (int k = 0; k < kKeyCount; ++k)
        std::printf(" %ld,%ld", std::lround(l.keyX[k]), std::lround(l.keyY[k]));
      std::printf(" pet %d,%d,%d,%d bounds %d,%d,%d,%d brand %d refresh %d disc %d\n", drawn.x, drawn.y, drawn.w,
                  drawn.h, l.bounds.x, l.bounds.y, l.bounds.w, l.bounds.h, l.s.brand, l.s.refreshPx, l.s.disc);
      const std::string path = std::string(dir) + "/" + name + ".pgm";
      FILE* f = std::fopen(path.c_str(), "wb");
      if (!f) {
        std::printf("FAIL cannot write %s\n", path.c_str());
        ++failures;
        continue;
      }
      std::fprintf(f, "P5\n%d %d\n255\n", s.w, s.h);
      std::fwrite(g.px.data(), 1, g.px.size(), f);
      std::fclose(f);
    }
}

// --sweep-left: the left hand's direction window from the grid (Back keeps priority, the left arc
// is steeper). Per candidate window: thumb arcs that open the menu (all / core / steep = chord >= 45 deg, the ones
// Back does not own), grid swipes the window shares with the SDK's Back (must be 0), near-vertical swipes that fire
// (the 14 deg guarantee), and the dominant-axis swipes it takes (cost).
static void sweepLeft() {
  const float los[] = {45.5f, 46.0f, 47.0f, 48.0f, 50.0f, 52.0f, 55.0f};
  const float his[] = {72.0f, 75.0f, 78.0f, 80.0f};
  for (const Screen& s : kScreens) {
    std::printf("sweep-left %s (W %d H %d)\n  lo   hi  | arcs all   core    steep  | backOverlap vertFire | takes Down Right\n",
                s.name, s.w, s.h);
    for (float lo : los)
      for (float hi : his) {
        SwipeRule r;
        r.leftMinDeg = lo;
        r.leftMaxDeg = hi;
        int all = 0, allN = 0, core = 0, coreN = 0, steep = 0, steepN = 0;
        for (float rf = 0.5f; rf <= 1.001f; rf += 0.1f)
          for (float a0 = 0; a0 <= 40.1f; a0 += 5)
            for (float a1 = a0 + 20; a1 <= 90.1f; a1 += 5) {
              int sx, sy, ex, ey;
              arcEnds(s, true, rf * s.w, a0, a1, &sx, &sy, &ex, &ey);
              if (!onScreen(s, sx, sy) || !onScreen(s, ex, ey)) continue;
              Hand h;
              const bool ok = recognize(sx, sy, ex, ey, 350, s.w, s.h, -1.0f, &h, r);
              ++allN;
              all += ok;
              if (rf >= 0.6f && a0 <= 15.0f && a1 >= 55.0f) {
                ++coreN;
                core += ok;
              }
              if ((a0 + a1) / 2 >= 45.0f) {
                ++steepN;
                steep += ok;
              }
            }
        long overlap = 0, vert = 0, down = 0, right = 0;
        const float tlo = std::tan(lo * kPi / 180), thi = std::tan(hi * kPi / 180);
        forSwipes(s, 0, 359, [&](int sx, int sy, int ex, int ey) {
          const int dx = ex - sx, dy = ey - sy, adx = std::abs(dx);
          if (dx > 0 && dy > 0 && dy >= adx * tlo && dy <= adx * thi &&
              freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Left, sx, sy, ex, ey, s.w, s.h))
            ++overlap;
          Hand h;
          if (!recognize(sx, sy, ex, ey, 300, s.w, s.h, -1.0f, &h, r) || h != Hand::Left) return;
          const double deg = std::atan2(static_cast<double>(dy), static_cast<double>(dx)) * 180 / kPi;
          if (deg > 76.0 && deg < 104.0) ++vert;
          const auto d = freeink::ui::swipeDirection(sx, sy, ex, ey);
          down += d == freeink::ui::SwipeDir::Down;
          right += d == freeink::ui::SwipeDir::Right;
        });
        std::printf("  %4.1f %4.1f | %3d/%3d %3d/%3d %3d/%3d | %6ld %8ld | %7ld %5ld\n", lo, hi, all, allN, core, coreN,
                    steep, steepN, overlap, vert, down, right);
      }
  }
}

int main(int argc, char** argv) {
  if (argc > 1 && !std::strcmp(argv[1], "--sweep-left")) {
    sweepLeft();
    return 0;
  }
  testRecognizerRules();
  testArcSwipes();
  testExistingGesturesNeverFire();
  testChordPredicate();
  testSifliChord();
  testMachine();
  testLayoutAgainstMockup();
  testRowEqualsPixels();
  if (argc > 2 && !std::strcmp(argv[1], "--dump")) dump(argv[2]);
  std::printf("%s: %d checks, %d failures\n", failures ? "FAIL" : "PASS", checks, failures);
  return failures ? 1 : 0;
}
