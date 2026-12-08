#pragma once

#include <algorithm>

#include "components/UiDensity.h"

// The geometry of BoBo阅读's 首页 and 书库 (BoBoOS 2.6 round-3 design
// mockups), as pure
// functions of the screen so the host tests can hold them to the mockups'
// layout JSON. Values are (S3 3.97", Plus 4.7") logical pixels.
//
// 2.5.5 adds the Books kit below (the Apple Books
// layout on e-ink): the large-title row, the floating tab bar, the block flow
// that pages 主页 instead of scrolling it, the 之前读过 strip and the 书库
// cover grid. Kit sizes are S3 units through ui::px (Plus = x 1.4).
namespace boboread::layout {

// A screen rectangle, half-open.
struct Box {
  int x = 0, y = 0, w = 0, h = 0;
  int right() const { return x + w; }
  int bottom() const { return y + h; }
  int cx() const { return x + w / 2; }
  int cy() const { return y + h / 2; }
  bool contains(int px, int py) const { return w > 0 && h > 0 && px >= x && px < x + w && py >= y && py < y + h; }
};

inline constexpr int kMargin = ui::pick(24, 30);
// Bottom of what the status strip draws (top 10 / 12 + 20 / 26).
inline constexpr int kStripBottom = ui::pick(30, 38);
inline constexpr int kShadow = 2;

// --- 首页 (home-r3) ---------------------------------------------------------------
inline constexpr int kHomeColGap = ui::pick(16, 18);
inline constexpr int kHeroPercent = ui::pick(110, 125);  // hero cover = grid cover x 1.10 / 1.25
inline constexpr int kHeroTextGap = ui::pick(24, 30);    // hero cover -> text column
inline constexpr int kHeroTopGap = ui::pick(24, 30);     // status strip -> hero
inline constexpr int kGridTopGap = ui::pick(28, 40);     // hero -> grid
inline constexpr int kHomeRowGap = ui::pick(24, 30);
inline constexpr int kMinClearance = 10;  // grid (with its shadow) -> tab bar

struct Home {
  int cw = 0, ch = 0;  // grid cover
  int hw = 0, hh = 0;  // hero cover
  int heroY = 0, gridY = 0, rowGap = 0, colGap = 0;
  int textX = 0, textW = 0;
  int col(int i) const { return kMargin + i * (cw + colGap); }
  int row(int i) const { return gridY + i * (ch + rowGap); }
};

// Covers 2:3 in three columns flush with the margins, the hero 1.10 / 1.25 x a
// grid cover; when the grid (with its shadow) comes closer than 10 px to the
// tab bar the hero shrinks first (to 1.0), then the columns move apart.
inline Home home(const int screenWidth, const int tabTop, const int top = kStripBottom) {
  const int contentW = screenWidth - 2 * kMargin;
  Home L;
  L.rowGap = kHomeRowGap;
  const auto clearance = [&](const int percent, const int gap) {
    L.colGap = gap;
    L.cw = (contentW - 2 * gap) / 3;
    L.ch = L.cw * 3 / 2;
    L.hw = L.cw * percent / 100;
    L.hh = L.ch * percent / 100;
    L.heroY = top + kHeroTopGap;
    L.gridY = L.heroY + L.hh + kGridTopGap;
    return tabTop - (L.row(1) + L.ch + kShadow);
  };
  int percent = kHeroPercent, gap = kHomeColGap;
  int room = clearance(percent, gap);
  while (room < kMinClearance && percent > 100) room = clearance(--percent, gap);
  while (room < kMinClearance && gap < kHomeColGap + 12) room = clearance(percent, ++gap);
  L.textX = kMargin + L.hw + kHeroTextGap;
  L.textW = screenWidth - kMargin - L.textX;
  return L;
}

// --- 书库 (library-r3) -------------------------------------------------------------
inline constexpr int kHeaderTopGap = ui::pick(10, 12);  // status strip -> header row
inline constexpr int kHeaderH = ui::pick(48, 56);
inline constexpr int kFilterTopGap = ui::pick(10, 12);
inline constexpr int kFilterH = ui::pick(48, 56);       // a touch row; the labels' line box centred
inline constexpr int kListTopGap = ui::pick(14, 18);
inline constexpr int kThumbW = ui::pick(54, 72);
inline constexpr int kThumbH = ui::pick(81, 108);
inline constexpr int kThumbTextGap = ui::pick(16, 20);
inline constexpr int kListRowGap = ui::pick(18, 22);
inline constexpr int kListClearance = ui::pick(12, 16);  // last row (with its shadow) -> what follows
inline constexpr int kGridColGap = ui::pick(16, 18);     // covers view: the home grid's covers
inline constexpr int kGridRowGap = ui::pick(24, 30);

struct Library {
  int headerY = 0, headerH = 0, filterY = 0, filterH = 0, listY = 0;
  int thumbW = 0, thumbH = 0;  // list thumbnail / grid cover
  int colGap = 0, pitch = 0;   // grid column gap; row pitch
  int columns = 1, perPage = 1;
  int indicatorY = 0;
  int textX = 0;  // list rows
};

// Whole rows that keep the clearance and leave a small line for "1 / 2",
// which sits centred in what is left above the tab bar. At most `maxItems`.
inline Library library(const int screenWidth, const int tabTop, const int smallLineH, const bool grid,
                       const int maxItems) {
  Library L;
  const int contentW = screenWidth - 2 * kMargin;
  L.headerY = kStripBottom + kHeaderTopGap;
  L.headerH = kHeaderH;
  L.filterY = L.headerY + kHeaderH + kFilterTopGap;
  L.filterH = kFilterH;
  L.listY = L.filterY + kFilterH + kListTopGap;
  if (grid) {
    L.columns = 3;
    L.colGap = kGridColGap;
    L.thumbW = (contentW - 2 * kGridColGap) / 3;
    L.thumbH = L.thumbW * 3 / 2;
    L.pitch = L.thumbH + kGridRowGap;
  } else {
    L.thumbW = kThumbW;
    L.thumbH = kThumbH;
    L.pitch = kThumbH + kListRowGap;
    L.textX = kMargin + kThumbW + kThumbTextGap;
  }
  const int room = tabTop - kListClearance - smallLineH - (L.listY + L.thumbH + kShadow);
  int rows = room < 0 ? 1 : room / L.pitch + 1;
  rows = std::max(1, std::min(rows, maxItems / L.columns));
  L.perPage = rows * L.columns;
  const int last = L.listY + (rows - 1) * L.pitch + L.thumbH + kShadow;
  L.indicatorY = last + std::max(0, (tabTop - last - smallLineH) / 2);
  return L;
}

// === Books kit (2.5.5) =============================================================
namespace kit {
inline constexpr int kMargin = ui::px(24);        // 24 / 34
inline constexpr int kTitleTop = ui::px(6);       // status strip -> title row: 6 / 8
inline constexpr int kTitleRowH = ui::px(56);     // 56 / 78
inline constexpr int kSlot = ui::px(48);          // a round button's touch slot: 48 / 67
inline constexpr int kDisc = ui::px(40);          // and its disc: 40 / 56
inline constexpr int kSlotGap = ui::px(8);        // between two header buttons
inline constexpr int kRingStroke = ui::pick(2, 3);  // a Ring button's outline
inline constexpr int kCardRadius = ui::px(12);    // 12 / 17
inline constexpr int kCardStroke = ui::pick(1, 2);  // 1 px breaks up on the Plus glass
inline constexpr int kShadow = ui::pick(2, 3);
inline constexpr int kContentGap = ui::px(12);    // title row -> first block
inline constexpr int kSectionGap = ui::px(16);    // block -> block
inline constexpr int kHeadGap = ui::px(8);        // section heading -> what it heads
inline constexpr int kCardPad = ui::px(10);       // card edge -> cover / text
inline constexpr int kClearance = ui::px(10);     // content -> tab bar
// Floating tab bar: a stroked capsule, the current tab an inset black capsule.
inline constexpr int kTabW = ui::px(336);         // 336 / 470
inline constexpr int kTabH = ui::px(60);          // 60 / 84
inline constexpr int kTabInset = ui::pick(6, 10); // above the screen edge (touch boards)
inline constexpr int kTabPad = ui::px(4);         // capsule -> the current tab's inner capsule
inline constexpr int kTabStroke = ui::pick(2, 3);
inline constexpr int kTabIconGap = ui::pick(1, 2);  // icon -> label
// 阅读目标 gauge.
inline constexpr int kRingStrokeGauge = ui::px(12);  // 12 / 17
inline constexpr int kGaugeMaxR = ui::px(176);       // outer radius
inline constexpr int kGaugeMinR = ui::px(136);
// Page dots at the right edge (C13).
inline constexpr int kVDot = ui::pick(6, 8);
inline constexpr int kVDotGap = ui::pick(8, 10);
}  // namespace kit

// The large-title row under the status strip: the title at the margin, up to
// two round buttons at the right (slot 0 the rightmost).
struct TitleRow {
  Box row;
  Box slot[2];
  int buttonsLeft(int count) const { return count <= 0 ? row.right() : slot[std::min(count, 2) - 1].x; }
};

inline TitleRow titleRow(const int screenW, const int stripBottom) {
  TitleRow t;
  t.row = Box{kit::kMargin, stripBottom + kit::kTitleTop, screenW - 2 * kit::kMargin, kit::kTitleRowH};
  const int sy = t.row.y + (kit::kTitleRowH - kit::kSlot) / 2;
  t.slot[0] = Box{screenW - kit::kMargin - kit::kSlot, sy, kit::kSlot, kit::kSlot};
  t.slot[1] = Box{t.slot[0].x - kit::kSlotGap - kit::kSlot, sy, kit::kSlot, kit::kSlot};
  return t;
}

// The first content line under the title row.
inline int contentTop(const int stripBottom) { return stripBottom + kit::kTitleTop + kit::kTitleRowH + kit::kContentGap; }

// The floating capsule, centred, its bottom at `bottom`; `count` equal slots.
struct TabBar {
  Box bar;
  int count = 3;
  Box slot(const int i) const {
    const auto edge = [&](const int k) { return (2 * k * bar.w + count) / (2 * count); };
    return Box{bar.x + edge(i), bar.y, edge(i + 1) - edge(i), bar.h};
  }
  // The current tab's black inner capsule.
  Box inner(const int i) const {
    const Box s = slot(i);
    const int left = i == 0 ? kit::kTabPad : kit::kTabPad / 2;
    const int right = i == count - 1 ? kit::kTabPad : kit::kTabPad / 2;
    return Box{s.x + left, s.y + kit::kTabPad, s.w - left - right, s.h - 2 * kit::kTabPad};
  }
  int at(const int x, const int y) const {
    if (!bar.contains(x, y) || count <= 0) return -1;
    return std::clamp((x - bar.x) * count / std::max(1, bar.w), 0, count - 1);
  }
};

inline TabBar tabBar(const int screenW, const int bottom, const int count = 3) {
  TabBar t;
  t.count = count;
  const int w = std::min(kit::kTabW, screenW - 2 * kit::kMargin);
  t.bar = Box{(screenW - w) / 2, bottom - kit::kTabH, w, kit::kTabH};
  return t;
}

// Block flow: a page that would scroll on a phone is cut between whole blocks
// into screens of `band` px (e-ink pages, it does not scroll). Blocks keep their
// order; one that does not fit what is left of a screen starts the next one (a
// block taller than a screen gets one to itself). A flexible block (maxH > minH)
// then takes what its screen has left, up to maxH. Pure: the host tests run it.
struct FlowBlock {
  int minH = 0;
  int maxH = 0;  // <= minH: fixed height
  // Out:
  int page = 0;
  int y = 0;  // from the band's top
  int h = 0;
};

inline int flow(FlowBlock* blocks, const int n, const int band, const int gap) {
  int page = 0, y = 0;
  for (int i = 0; i < n; ++i) {
    FlowBlock& b = blocks[i];
    b.h = b.minH;
    if (b.h <= 0) {  // nothing to show: no room taken, no gap
      b.page = page;
      b.y = y;
      continue;
    }
    const int at = y > 0 ? y + gap : 0;
    if (at > 0 && at + b.h > band) {
      ++page;
      b.page = page;
      b.y = 0;
    } else {
      b.page = page;
      b.y = at;
    }
    y = b.y + b.h;
  }
  const int pages = n > 0 ? page + 1 : 1;
  // Leftover of each screen to its flexible blocks, in order; later blocks on the screen move down.
  for (int p = 0; p < pages; ++p) {
    int used = 0;
    for (int i = 0; i < n; ++i)
      if (blocks[i].page == p && blocks[i].h > 0) used = std::max(used, blocks[i].y + blocks[i].h);
    int spare = band - used;
    int shift = 0;
    for (int i = 0; i < n; ++i) {
      FlowBlock& b = blocks[i];
      if (b.page != p) continue;
      b.y += shift;
      if (spare > 0 && b.maxH > b.h && b.h > 0) {
        const int grow = std::min(spare, b.maxH - b.h);
        b.h += grow;
        spare -= grow;
        shift += grow;
      }
    }
  }
  return pages;
}

// 之前读过: one whole card at the margin and the next one peeking in from the
// right edge (cut by the screen). Card i of `count` with `first` at the margin.
struct Carousel {
  int x0 = 0, cardW = 0, gap = 0, screenW = 0;
  int x(const int i, const int first) const { return x0 + (i - first) * (cardW + gap); }
  // The cards before `first` are gone (no sliver at the left edge); the next one peeks in at the right.
  bool visible(const int i, const int first) const { return i >= first && x(i, first) < screenW; }
};

inline Carousel carousel(const int screenW) {
  Carousel c;
  c.screenW = screenW;
  c.x0 = kit::kMargin;
  c.gap = ui::px(12);
  const int contentW = screenW - 2 * kit::kMargin;
  c.cardW = contentW * 340 / 432;  // S3: 340 of 432, the next card shows 104 px
  return c;
}

// 书库's covers: `columns` 2:3 covers flush with the margins, a caption line
// ("35%" and "…") under each; as many whole rows as fit [top, bottom) but at
// most `maxRows`, at least two (a short screen shrinks the covers instead).
struct Grid {
  int columns = 3, rows = 2, coverW = 0, coverH = 0, colGap = 0, rowGap = 0, captionH = 0, top = 0, x0 = 0;
  int perPage() const { return columns * rows; }
  int pitch() const { return coverH + captionH + rowGap; }
  Box cover(const int i) const {
    return Box{x0 + (i % columns) * (coverW + colGap), top + (i / columns) * pitch(), coverW, coverH};
  }
  Box caption(const int i) const {
    const Box c = cover(i);
    return Box{c.x, c.bottom() + kit::kShadow, c.w, captionH - kit::kShadow};
  }
  int bottom() const { return top + rows * pitch() - rowGap; }
};

inline Grid libraryGrid(const int screenW, const int top, const int bottom, const int captionH, const int columns,
                        const int maxRows) {
  Grid g;
  g.columns = std::max(1, columns);
  g.colGap = ui::px(16);
  g.rowGap = ui::px(18);
  g.captionH = captionH;
  g.top = top;
  g.x0 = kit::kMargin;
  const int contentW = screenW - 2 * kit::kMargin;
  g.coverW = (contentW - (g.columns - 1) * g.colGap) / g.columns;
  g.coverH = g.coverW * 3 / 2;
  const int band = std::max(0, bottom - top);
  int rows = (band + g.rowGap) / std::max(1, g.coverH + captionH + g.rowGap);
  if (rows < 2) {  // two rows of shorter covers, the width following the height
    rows = 2;
    g.coverH = std::max(ui::px(60), (band + g.rowGap) / 2 - captionH - g.rowGap);
    g.coverW = std::min(g.coverW, g.coverH * 2 / 3);
  } else if (rows < maxRows) {
    // A page of books rather than a band of white under them: one more row when it costs the covers no more
    // than a fifth of their size.
    const int h = (band + g.rowGap) / (rows + 1) - captionH - g.rowGap;
    if (h * 5 >= g.coverH * 4) {
      ++rows;
      g.coverH = h;
      g.coverW = h * 2 / 3;
    }
  }
  // Narrower covers spread out: the outer ones stay flush with the margins.
  if (g.columns > 1) g.colGap = std::max(g.colGap, (contentW - g.columns * g.coverW) / (g.columns - 1));
  g.rows = std::max(1, std::min(rows, maxRows));
  return g;
}

// Week dots: seven equal slots across the content width, a disc centred in each.
inline Box weekSlot(const int screenW, const int y, const int h, const int i) {
  const int contentW = screenW - 2 * kit::kMargin;
  const int a = kit::kMargin + (i * contentW + 3) / 7;
  const int b = kit::kMargin + ((i + 1) * contentW + 3) / 7;
  return Box{a, y, b - a, h};
}

}  // namespace boboread::layout
