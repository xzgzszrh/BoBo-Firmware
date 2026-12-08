// Host contract of BoBo阅读's Books kit (2.5.5): the
// layout math in BoBoFlatLayout.h (title row, floating tab bar, block flow,
// 之前读过 strip, 书库 grid), the gauge raster (BoBoGauge.h) and the goal
// helpers (BoBoGoal.h). Build twice: -DFREEINK_DEVICE_METALIO_EINK4PLUS=0 / =1.
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>

#include "activities/boboread/BoBoFlatLayout.h"
#include "activities/boboread/BoBoGauge.h"
#include "activities/boboread/BoBoGoal.h"

namespace L = boboread::layout;
namespace K = boboread::layout::kit;
namespace G = boboread::gauge;
namespace goal = boboread::goal;

namespace {
constexpr int kW = ui::pick(480, 684), kH = ui::pick(800, 1216);
constexpr int kStrip = ui::pick(30, 38);

void titleRow() {
  const auto t = L::titleRow(kW, kStrip);
  if constexpr (ui::kLargeScreen) {
    assert(t.row.x == 34 && t.row.y == 46 && t.row.w == 616 && t.row.h == 78);
    assert(t.slot[0].x == 583 && t.slot[0].y == 51 && t.slot[0].w == 67);
    assert(t.slot[1].x == 505);
  } else {
    // UI.md 5.1: title row 36-92, slots (352,40) and (408,40), 48 x 48.
    assert(t.row.x == 24 && t.row.y == 36 && t.row.w == 432 && t.row.h == 56);
    assert(t.slot[0].x == 408 && t.slot[0].y == 40 && t.slot[0].w == 48 && t.slot[0].h == 48);
    assert(t.slot[1].x == 352 && t.slot[1].y == 40);
    assert(L::contentTop(kStrip) == 104);
  }
  assert(t.buttonsLeft(0) == t.row.right() && t.buttonsLeft(2) == t.slot[1].x);
  // Touch slots at least 48 / 67 px and apart.
  assert(t.slot[0].w >= ui::px(48) && t.slot[1].right() <= t.slot[0].x);
}

void tabBar() {
  const auto b = L::tabBar(kW, kH - K::kTabInset, 3);
  if constexpr (ui::kLargeScreen) {
    assert(b.bar.w == 470 && b.bar.h == 84 && b.bar.x == 107 && b.bar.bottom() == 1206);
  } else {
    // UI.md 5.1: capsule (72,734,336,60), slots 112 wide.
    assert(b.bar.x == 72 && b.bar.y == 734 && b.bar.w == 336 && b.bar.h == 60);
    assert(b.slot(0).w == 112 && b.slot(1).x == 184 && b.slot(2).right() == 408);
  }
  int covered = 0;
  for (int i = 0; i < 3; ++i) {
    const auto s = b.slot(i), in = b.inner(i);
    covered += s.w;
    assert(in.x > s.x - K::kTabPad && in.right() <= s.right() && in.y == s.y + K::kTabPad);
    assert(b.at(s.cx(), s.cy()) == i && s.w >= ui::px(48));
  }
  assert(covered == b.bar.w && b.at(b.bar.x - 1, b.bar.cy()) == -1 && b.at(b.bar.cx(), b.bar.y - 1) == -1);
  // A narrow screen keeps the margins.
  const auto narrow = L::tabBar(300, 700, 3);
  assert(narrow.bar.x >= K::kMargin && narrow.bar.right() <= 300 - K::kMargin);
}

void flow() {
  L::FlowBlock b[4] = {{100, 0}, {100, 0}, {100, 0}, {0, 0}};
  assert(L::flow(b, 4, 250, 10) == 2);
  assert(b[0].page == 0 && b[0].y == 0 && b[1].page == 0 && b[1].y == 110 && b[2].page == 1 && b[2].y == 0);
  assert(b[3].h == 0);  // an empty block takes nothing
  // A flexible block takes what its screen has left, up to its maximum.
  L::FlowBlock f[3] = {{100, 0}, {50, 200}, {120, 0}};
  assert(L::flow(f, 3, 250, 10) == 2);
  assert(f[1].page == 0 && f[1].y == 110 && f[1].h == 140 && f[2].page == 1);
  L::FlowBlock g[2] = {{50, 100}, {20, 0}};
  assert(L::flow(g, 2, 250, 10) == 1);
  assert(g[0].h == 100 && g[1].y == 110);  // the block after a grown one moves down with it
  // Taller than a screen: a screen to itself.
  L::FlowBlock t[3] = {{40, 0}, {300, 0}, {40, 0}};
  assert(L::flow(t, 3, 250, 10) == 3 && t[1].page == 1 && t[1].y == 0 && t[2].page == 2);
}

void carousel() {
  const auto c = L::carousel(kW);
  if constexpr (!ui::kLargeScreen) {
    // UI.md 5.1: card (24, 322, 340), the next at 376 shows 104 px.
    assert(c.cardW == 340 && c.x(0, 0) == 24 && c.x(1, 0) == 376);
  }
  assert(c.visible(0, 0) && c.visible(1, 0) && !c.visible(2, 0) && !c.visible(0, 1));
  assert(c.x(1, 1) == K::kMargin && kW - c.x(1, 0) >= ui::px(80));  // the next card shows enough to tap
}

void grid() {
  const int top = L::contentTop(kStrip);
  const int tabTop = kH - K::kTabInset - K::kTabH;
  const int pager = ui::pick(30, 41);
  const auto g = L::libraryGrid(kW, top, tabTop - K::kClearance - pager, ui::pick(30, 42), 3, ui::pick(2, 3));
  if constexpr (ui::kLargeScreen) {
    // Three to a row; a third row for covers a little narrower, spread flush with the margins.
    assert(g.columns == 3 && g.rows == 3 && g.perPage() == 9);
    assert(g.coverW >= 160 && g.cover(0).x == K::kMargin && g.cover(2).right() >= kW - K::kMargin - 2);
  } else {
    assert(g.columns == 3 && g.rows == 2 && g.perPage() == 6);
    assert(g.coverW == 133 && g.coverH == 199 && g.cover(1).x == 173 && g.cover(3).y == top + 199 + 30 + 18);
  }
  assert(g.perPage() <= 12);  // HomeCoverCache::MAX_COVERS
  assert(g.cover(g.columns - 1).right() <= kW - K::kMargin && g.bottom() <= tabTop - K::kClearance - pager);
  assert(g.caption(0).y >= g.cover(0).bottom() && g.caption(0).bottom() <= g.cover(g.columns).y);
  // A short screen keeps two rows of smaller covers.
  const auto s = L::libraryGrid(kW, top, top + ui::px(400), ui::pick(30, 42), 3, 3);
  assert(s.rows == 2 && s.bottom() <= top + ui::px(400) + 1 && s.coverW * 3 / 2 <= s.coverH + 2);
  // Week slots tile the content width.
  assert(L::weekSlot(kW, 0, 40, 0).x == K::kMargin && L::weekSlot(kW, 0, 40, 6).right() == kW - K::kMargin);
}

int count(const G::Raster& r, const G::Ink ink, int x0, int x1, int y0, int y1) {
  int n = 0;
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x) n += r.pixel(x, y) == ink;
  return n;
}

void gaugeRaster() {
  G::Ring ring;
  ring.cx = 240, ring.cy = 712, ring.rMid = 170, ring.half = 6;
  // Empty: track only, mirror-symmetric, the round end caps reach under the base line.
  ring.permille = 0;
  {
    const G::Raster r(ring);
    assert(count(r, G::Ink::Fill, r.left(), r.right(), r.top(), r.bottom()) == 0);
    for (int y = r.top(); y < r.bottom(); ++y)
      for (int x = r.left(); x < 240; ++x) assert(r.pixel(x, y) == r.pixel(479 - x, y));
    assert(r.pixel(240, 712 - 170) == G::Ink::Track);
    assert(r.pixel(240, 712 - 170 - 8) == G::Ink::None && r.pixel(240, 712 - 170 + 8) == G::Ink::None);
    assert(r.pixel(70, 714) == G::Ink::Track);   // the left cap, under the centre line
    assert(r.pixel(70, 712 + 8) == G::Ink::None);
    assert(r.pixel(240, 714) == G::Ink::None);   // inside the ring
  }
  // Half: the left quarter fills up to the top.
  ring.permille = 500;
  {
    const G::Raster r(ring);
    assert(r.pixel(200, 712 - 168) == G::Ink::Fill && r.pixel(280, 712 - 168) == G::Ink::Track);
    assert(r.pixel(70, 714) == G::Ink::Fill);  // the fill's start cap
    assert(r.pixel(410, 714) == G::Ink::Track);
    // The fill's round end pokes past 12 o'clock by at most half the band.
    assert(count(r, G::Ink::Fill, 247, 480, 0, 800) == 0);
    // row() paints what pixel() says, run by run.
    for (int y = r.top(); y < r.bottom(); ++y) {
      std::map<int, G::Ink> seen;
      r.row(y, 0, 480, [&](const int x, const int len, const G::Ink ink) {
        assert(len > 0 && ink != G::Ink::None);
        for (int k = x; k < x + len; ++k) {
          assert(!seen.count(k));
          seen[k] = ink;
        }
      });
      for (int x = r.left(); x < r.right(); ++x) {
        const G::Ink want = r.pixel(x, y);
        const auto it = seen.find(x);
        assert((it == seen.end() ? G::Ink::None : it->second) == want);
      }
    }
  }
  ring.permille = 1000;
  {
    const G::Raster r(ring);
    assert(count(r, G::Ink::Track, r.left(), r.right(), r.top(), r.bottom()) == 0);
    assert(r.pixel(410, 714) == G::Ink::Fill);
  }
  // Full ring (the title row's mini ring): a quarter from 12 o'clock clockwise.
  G::Ring mini;
  mini.cx = 20, mini.cy = 20, mini.rMid = 17, mini.half = 1.5f, mini.full = true, mini.permille = 250;
  const G::Raster m(mini);
  assert(m.pixel(32, 7) == G::Ink::Fill);    // upper right
  assert(m.pixel(7, 32) == G::Ink::Track);   // lower left
  assert(m.pixel(32, 32) == G::Ink::Track);  // lower right, past the fill
  assert(m.pixel(20, 20) == G::Ink::None);
  assert(m.pixel(19, 3) == G::Ink::Fill);    // the round start cap reaches back past 12 o'clock
  mini.permille = 0;
  const G::Raster empty(mini);
  assert(count(empty, G::Ink::Fill, 0, 40, 0, 40) == 0 && count(empty, G::Ink::Track, 0, 40, 0, 40) > 80);
  assert(G::trackDot(0, 0) && !G::trackDot(1, 0) && !G::trackDot(0, 1));
}

void goals() {
  assert(goal::minutesOf(0) == goal::kDefaultMinutes && goal::minutesOf(30) == 30 && goal::minutesOf(7) == 10);
  assert(goal::yearOf(0) == 3 && goal::yearOf(12) == 12);
  char s[16];
  goal::clock(0, s, sizeof(s));
  assert(strcmp(s, "0:00") == 0);
  goal::clock(3900 + 59, s, sizeof(s));
  assert(strcmp(s, "1:05") == 0);
  assert(goal::permille(300, 600) == 500 && goal::permille(1200, 600) == 1000 && goal::permille(5, 0) == 0);
  // Days 100..: goal 600 s. Read: 95-97 (3 days), 99 (1), 100 not yet today.
  std::map<int32_t, uint32_t> days{{95, 600}, {96, 900}, {97, 600}, {98, 100}, {99, 700}};
  const auto read = [&](const int32_t d) -> uint32_t {
    const auto it = days.find(d);
    return it == days.end() ? 0 : it->second;
  };
  int cur = 0, best = 0;
  goal::streaks(100, 600, read, cur, best);
  assert(cur == 1 && best == 3);  // today still open: yesterday's run counts
  days[100] = 600;
  goal::streaks(100, 600, read, cur, best);
  assert(cur == 2 && best == 3);
  days[98] = 600;
  goal::streaks(100, 600, read, cur, best);
  assert(cur == 6 && best == 6);
  goal::streaks(100, 0, read, cur, best);
  assert(cur == 0 && best == 0);
  // The week of day 100, a Wednesday (weekdayMon0 2): Mon met, Tue short, Wed (today) open, Thu.. future.
  days = {{98, 600}, {99, 10}};
  goal::Dot dots[7];
  goal::week(100, 2, 600, read, dots);
  assert(dots[0] == goal::Dot::Met && dots[1] == goal::Dot::Missed && dots[2] == goal::Dot::Open);
  for (int i = 3; i < 7; ++i) assert(dots[i] == goal::Dot::Future);
  days[100] = 601;
  goal::week(100, 2, 600, read, dots);
  assert(dots[2] == goal::Dot::Met);
}
}  // namespace

int main() {
  titleRow();
  tabBar();
  flow();
  carousel();
  grid();
  gaugeRaster();
  goals();
  std::printf("%s Books kit: OK\n", ui::kLargeScreen ? "Plus" : "S3");
  return 0;
}
