#include "ReaderChromeUi.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "activities/boboread/BoBoFlatUi.h"
#include "activities/boboread/BoBoReadUi.h"
#include "components/UiChrome.h"
#include "components/icons/controlCenterIcons.h"
#include "components/icons/customListIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/readerMenuIcons.h"
#include "fontIds.h"

namespace readerchrome {
namespace {
namespace flat = boboread::flat;
namespace kit = boboread::layout::kit;
namespace chrome = ui::chrome;

// --- Shared geometry (S3 units, Plus x 1.4; the approved mockups) ---
constexpr int kEdgePad = ui::px(12);    // screen edge -> a band button's slot
constexpr int kTopBand = ui::px(72);    // nominal band heights before they move into a line gap
constexpr int kBottomPad = ui::px(24);  // bottom buttons above the edge
constexpr int kTrackGap = ui::px(36);   // band button slot -> the track
constexpr int kTrackLift = ui::px(8);   // the track above the buttons' centre line
constexpr int kTrackH = ui::pick(2, 3);
constexpr int kFillH = ui::pick(4, 6);
constexpr int kKnob = ui::px(12);
constexpr int kSnapMax = ui::px(40);  // how far a band / sheet edge may move to reach a gap

constexpr int kInset = ui::px(10);    // screen edge -> a card
constexpr int kRadius = ui::px(26);   // a card's corners
constexpr int kLine = 2;              // a card's outline
constexpr int kPad = ui::px(17);      // card edge -> its content
constexpr int kOutline = ui::pick(2, 3);   // capsules and tiles
constexpr int kSelected = ui::pick(4, 5);  // the theme in use: its tile's frame
constexpr int kCursorGap = ui::pick(3, 4);
constexpr int kCursorW = ui::pick(2, 3);
constexpr int kUnderlineH = ui::pick(3, 4);
constexpr int kHair = 1;

constexpr int kSheetH = ui::px(464);  // 主题与设置 and 自定义 share it

struct Insets {
  int top = 0, right = 0, bottom = 0, left = 0;
};

Insets insetsOf(const GfxRenderer& r) {
  Insets i;
  r.getOrientedViewableTRBL(&i.top, &i.right, &i.bottom, &i.left);
  return i;
}

// The band edge moved to the middle of the nearest gap between text lines (down: the top band's
// bottom edge; up: a bottom band's / sheet's top edge), at most maxGrow away; unchanged without one.
int snapEdge(const GfxRenderer& r, const int edge, const bool down, const int maxGrow) {
  const int width = r.getScreenWidth(), height = r.getScreenHeight();
  if (edge <= 0 || edge >= height) return edge;
  const auto ink = [&](const int y) { return y >= 0 && y < height && r.rowHasInk(y, 0, width); };
  if (down) {
    bool above = false;
    for (int y = edge - 1; y >= 0 && !above; --y) above = ink(y);
    if (!above) return edge;
    int gt = edge;
    if (ink(edge)) {
      while (gt < height && ink(gt)) ++gt;
    } else {
      while (gt > 0 && !ink(gt - 1)) --gt;
    }
    while (gt < height && gt - edge <= maxGrow) {
      int gb = gt;
      while (gb < height && !ink(gb)) ++gb;
      if (gb >= height) return edge;
      const int mid = (gt + gb) / 2;
      if (mid >= edge) return mid - edge <= maxGrow ? mid : edge;
      gt = gb;
      while (gt < height && ink(gt)) ++gt;
    }
    return edge;
  }
  bool below = false;
  for (int y = edge; y < height && !below; ++y) below = ink(y);
  if (!below) return edge;
  int gb = edge;
  if (ink(edge)) {
    while (gb > 0 && ink(gb - 1)) --gb;
  } else {
    while (gb < height && !ink(gb)) ++gb;
  }
  while (gb > 0 && edge - gb <= maxGrow) {
    int gt = gb;
    while (gt > 0 && !ink(gt - 1)) --gt;
    if (gt <= 0) return edge;
    const int mid = (gt + gb) / 2;
    if (mid <= edge) return edge - mid <= maxGrow ? mid : edge;
    gb = gt;
    while (gb > 0 && ink(gb - 1)) --gb;
  }
  return edge;
}

int lineH(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

// Text struck twice, 1 px apart (titles, labels that lead a row).
void heavyText(const GfxRenderer& r, const int font, const int x, const int y, const std::string& s,
               const bool heavy = true, const bool black = true) {
  flat::drawText(r, font, x, y, s, black);
  if (heavy) flat::drawText(r, font, x + 1, y, s, black);
}

// Centred on (cx, cy) by its line box.
void centred(const GfxRenderer& r, const int font, const int cx, const int cy, const std::string& s,
             const bool heavy = false, const bool black = true) {
  heavyText(r, font, cx - flat::textWidth(r, font, s) / 2, cy - lineH(r, font) / 2, s, heavy, black);
}

// A fully enclosed card: white, rounded on all four corners, a 2 px outline.
void card(const GfxRenderer& r, const Box& b, const int radius = kRadius) {
  r.fillRoundedRect(b.x, b.y, b.w, b.h, radius, Color::White);
  r.drawRoundedRect(b.x, b.y, b.w, b.h, kLine, radius, true);
}

// The button cursor around a round button's disc.
void focusDisc(const GfxRenderer& r, const Box& slot) {
  const int d = kit::kDisc + 2 * ui::pick(4, 5);
  chrome::strokeCircle(r, slot.cx() - d / 2, slot.cy() - d / 2, d, ui::pick(2, 3), true);
}

// The button cursor around a box.
void focusFrame(const GfxRenderer& r, const Box& b, const int radius) {
  const int o = kCursorGap + kCursorW;
  r.drawRoundedRect(b.x - o, b.y - o, b.w + 2 * o, b.h + 2 * o, kCursorW, radius + o, true);
}

// The button cursor under one part of a capsule (its fill already shows the state).
void focusUnderline(const GfxRenderer& r, const Box& part) {
  const int w = part.w / 2;
  r.fillRect(part.cx() - w / 2, part.bottom() + kCursorGap, w, kUnderlineH, true);
}

bool focused(const Hit fh, const int fi, const Hit hit, const int index = 0) { return fh == hit && fi == index; }

// A Solid round button; the button cursor rings it.
void button(const GfxRenderer& r, const Box& slot, const flat::Glyph glyph, const bool hasFocus) {
  flat::roundButton(r, slot, flat::Round::Solid, nullptr, glyph);
  if (hasFocus) focusDisc(r, slot);
}

// A sun: a disc and eight rays.
void sun(const GfxRenderer& r, const int cx, const int cy, const int core, const int ray, const bool black = true) {
  chrome::fillCircle(r, cx - core, cy - core, 2 * core, black);
  static constexpr int kDx[8] = {0, 7, 10, 7, 0, -7, -10, -7};
  static constexpr int kDy[8] = {-10, -7, 0, 7, 10, 7, 0, -7};
  const int in = core + ui::pick(2, 3);
  for (int i = 0; i < 8; ++i) {
    const int x0 = cx + kDx[i] * in / 10, y0 = cy + kDy[i] * in / 10;
    const int x1 = cx + kDx[i] * (in + ray) / 10, y1 = cy + kDy[i] * (in + ray) / 10;
    r.drawLine(x0, y0, x1, y1, 2, black);
  }
}

// A crescent: a disc with a disc of the background cut out of its upper right.
void moon(const GfxRenderer& r, const int cx, const int cy, const int radius, const bool black = true) {
  chrome::fillCircle(r, cx - radius, cy - radius, 2 * radius, black);
  const int cut = radius * 86 / 100;
  const int ox = cx + radius * 55 / 100, oy = cy - radius * 42 / 100;
  chrome::fillCircle(r, ox - cut, oy - cut, 2 * cut, !black);
}

// An outlined (or solid) capsule with a label, centred.
void pill(const GfxRenderer& r, const Box& b, const char* label, const bool solid, const int font = UI_10_FONT_ID) {
  if (solid) {
    chrome::fillCapsule(r, Rect{b.x, b.y, b.w, b.h}, true);
  } else {
    chrome::fillCapsule(r, Rect{b.x, b.y, b.w, b.h}, false);
    chrome::strokeCapsule(r, Rect{b.x, b.y, b.w, b.h}, kOutline);
  }
  if (label && *label) centred(r, font, b.cx(), b.cy(), label, true, !solid);
}

// A segmented control: an outlined capsule, the chosen part an inset black capsule in white ink.
void segmented(const GfxRenderer& r, const Box& b, const char* const* labels, const int n, const int sel,
               const int font, Targets& targets, const Hit hit, const int indexBase, const int row,
               const Hit fh, const int fi) {
  chrome::fillCapsule(r, Rect{b.x, b.y, b.w, b.h}, false);
  chrome::strokeCapsule(r, Rect{b.x, b.y, b.w, b.h}, kOutline);
  if (n <= 0) return;
  const int inset = ui::pick(4, 5);
  for (int i = 0; i < n; ++i) {
    const int x0 = b.x + b.w * i / n, x1 = b.x + b.w * (i + 1) / n;
    const Box part{x0, b.y, x1 - x0, b.h};
    if (i == sel) {
      const Box in{part.x + inset, part.y + inset, part.w - 2 * inset, part.h - 2 * inset};
      chrome::fillCapsule(r, Rect{in.x, in.y, in.w, in.h}, true);
    }
    if (labels && labels[i]) {
      const std::string s = flat::truncate(r, font, labels[i], part.w - 2 * inset - ui::px(4));
      centred(r, font, part.cx(), part.cy(), s, true, i != sel);
    }
    targets.add(hit, indexBase + i, part, row);
    if (focused(fh, fi, hit, indexBase + i)) focusUnderline(r, part);
  }
}

// A switch, the Books kit's.
void toggleAt(const GfxRenderer& r, const int right, const int cy, const bool on) { boboread::drawToggle(r, right, cy, on); }

// A track: a thin line, the filled part, a round knob.
void trackAt(const GfxRenderer& r, const int x0, const int x1, const int cy, const int permille, const bool knob = true) {
  const int w = std::max(1, x1 - x0);
  const int p = std::clamp(permille, 0, 1000);
  flat::progressBar(r, x0, cy - kFillH / 2, w, p, kTrackH, kFillH);
  if (knob) {
    const int d = ui::px(20);
    const int kx = x0 + (w * p + 500) / 1000;
    chrome::fillCircle(r, kx - d / 2, cy - d / 2, d, false);
    chrome::strokeCircle(r, kx - d / 2, cy - d / 2, d, kOutline, true);
  }
}

// − | + : an outlined capsule split in two.
constexpr int kStepW = ui::px(107);
constexpr int kStepH = ui::px(37);
void stepperAt(const GfxRenderer& r, const Box& b) {
  chrome::fillCapsule(r, Rect{b.x, b.y, b.w, b.h}, false);
  chrome::strokeCapsule(r, Rect{b.x, b.y, b.w, b.h}, kOutline);
  r.fillRect(b.cx() - 1, b.y + b.h / 4, 2, b.h / 2, true);
  const int arm = ui::px(8), t = ui::pick(2, 3);
  const int mx = b.x + b.w / 4, px = b.x + b.w * 3 / 4, cy = b.cy();
  r.fillRect(mx - arm, cy - t / 2, 2 * arm, t, true);
  r.fillRect(px - arm, cy - t / 2, 2 * arm, t, true);
  r.fillRect(px - t / 2, cy - arm, t, 2 * arm, true);
}

// Small line icons the kit has no bitmap for.
void chevronLeft(const GfxRenderer& r, const int cx, const int cy, const bool black = true) {
  const int a = ui::px(7), t = ui::pick(2, 3);
  r.drawLine(cx + a / 2, cy - a, cx - a / 2, cy, t, black);
  r.drawLine(cx - a / 2, cy, cx + a / 2, cy + a, t, black);
}
void slidersIcon(const GfxRenderer& r, const int cx, const int cy) {
  const int w = ui::px(11), gap = ui::px(7), knob = ui::px(8), t = ui::pick(2, 3);
  static constexpr int kKnobAt[3] = {4, -5, 2};  // tenths of w
  for (int i = 0; i < 3; ++i) {
    const int y = cy + (i - 1) * gap;
    r.fillRect(cx - w, y - t / 2, 2 * w, t, true);
    const int kx = cx + kKnobAt[i] * w / 10;
    chrome::fillCircle(r, kx - knob / 2, y - knob / 2, knob, false);
    chrome::strokeCircle(r, kx - knob / 2, y - knob / 2, knob, t, true);
  }
}
void screenshotIcon(const GfxRenderer& r, const int cx, const int cy) {
  const int a = ui::px(12), k = ui::px(5), t = ui::pick(2, 3);
  for (const int sx : {-1, 1}) {
    for (const int sy : {-1, 1}) {
      const int x = cx + sx * a, y = cy + sy * a;
      r.fillRect(sx < 0 ? x : x - k, y - (sy < 0 ? 0 : t - 1), k, t, true);
      r.fillRect(x - (sx < 0 ? 0 : t - 1), sy < 0 ? y : y - k, t, k, true);
    }
  }
  const int d = ui::px(9);
  chrome::strokeCircle(r, cx - d / 2, cy - d / 2, d, t, true);
}
void qrIcon(const GfxRenderer& r, const int cx, const int cy) {
  const int q = ui::px(8), o = ui::px(12), t = ui::pick(2, 3);
  r.drawRect(cx - o, cy - o, q, q, t, true);
  r.drawRect(cx + o - q, cy - o, q, q, t, true);
  r.drawRect(cx - o, cy + o - q, q, q, t, true);
  const int s = ui::px(4);
  r.fillRect(cx + o - q, cy + o - q, s, s, true);
  r.fillRect(cx + o - s, cy + o - s, s, s, true);
}
void pencilIcon(const GfxRenderer& r, const int cx, const int cy) {
  const int a = ui::px(8), t = ui::pick(2, 3);
  r.drawLine(cx - a, cy + a, cx + a - ui::px(2), cy - a + ui::px(2), t + 1, true);
  r.drawLine(cx - a, cy + a, cx - a + ui::px(4), cy + a, t, true);
  r.drawLine(cx - a, cy + a, cx - a, cy + a - ui::px(4), t, true);
}
void jumpIcon(const GfxRenderer& r, const int cx, const int cy, const bool black = true) {
  const int a = ui::px(9), t = ui::pick(2, 3);
  r.fillRect(cx - a, cy - t / 2, 2 * a, t, black);
  r.drawLine(cx + a - ui::px(6), cy - ui::px(6), cx + a, cy, t, black);
  r.drawLine(cx + a, cy, cx + a - ui::px(6), cy + ui::px(6), t, black);
  r.fillRect(cx - a, cy - ui::px(7), t, ui::px(14), black);
}
void checkMark(const GfxRenderer& r, const int cx, const int cy, const int s, const bool black) {
  const int t = ui::pick(2, 3) + 1;
  r.drawLine(cx - s * 3 / 10, cy, cx - s / 12, cy + s * 2 / 10, t, black);
  r.drawLine(cx - s / 12, cy + s * 2 / 10, cx + s * 3 / 10, cy - s * 2 / 10, t, black);
}

const freeink::Icon& iconFor(const MoreIcon icon) {
  switch (icon) {
    case MoreIcon::Rotate:
      return icon_cc_r_rotate;
    case MoreIcon::AutoTurn:
      return icon_cc_play_l;
    case MoreIcon::Home:
#if FREEINK_DEVICE_METALIO_EINK4PLUS
      return icon_home_30;
#else
      return icon_home_24;
#endif
    case MoreIcon::Trash:
      return icon_rmenu_trash;
    case MoreIcon::Sync:
      return icon_cc_q_refresh;
    case MoreIcon::Marks:
      return icon_rmenu_marks;
    case MoreIcon::Cloud:
      return icon_rmenu_cloud;
    case MoreIcon::Shelf:
      return icon_rmenu_shelf_add;
    case MoreIcon::Gear:
    default:
      return icon_cc_h_settings;
  }
}

void drawMoreIcon(const GfxRenderer& r, const MoreIcon icon, const Box& slot) {
  switch (icon) {
    case MoreIcon::None:
      return;
    case MoreIcon::Screenshot:
      screenshotIcon(r, slot.cx(), slot.cy());
      return;
    case MoreIcon::Qr:
      qrIcon(r, slot.cx(), slot.cy());
      return;
    default:
      flat::iconInSlot(r, iconFor(icon), slot, true);
      return;
  }
}

// The free card area of a screen: inside the insets, kInset from each edge.
Box screenBox(const GfxRenderer& r) {
  const Insets in = insetsOf(r);
  return Box{in.left + kInset, in.top + kInset, r.getScreenWidth() - in.left - in.right - 2 * kInset,
             r.getScreenHeight() - in.top - in.bottom - 2 * kInset};
}

// 主题与设置 / 自定义: one card over the lower page, its top in a gap between two text lines
// (measured on the clean page), the page above left as it is.
Box sheetBox(const GfxRenderer& r, Edges& edges, const bool measure) {
  const Box s = screenBox(r);
  const int nominal = std::max(s.y, s.bottom() - kSheetH);
  if (measure || edges.sheet < 0) edges.sheet = snapEdge(r, nominal, /*down=*/false, kSnapMax);
  const int top = std::clamp(edges.sheet, s.y, nominal);
  // The page's own footer would show around the card's foot: the strip from the card's top down is paper.
  r.fillRect(0, top, r.getScreenWidth(), r.getScreenHeight() - top, false);
  return Box{s.x, top, s.w, s.bottom() - top};
}
}  // namespace

void measureSheet(const GfxRenderer& r, Edges& edges) {
  const Box s = screenBox(r);
  edges.sheet = snapEdge(r, std::max(s.y, s.bottom() - kSheetH), /*down=*/false, kSnapMax);
}

// --- The toolbar ---------------------------------------------------------------------------------

void drawChrome(const GfxRenderer& r, const ChromeModel& m, Edges& edges, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth(), H = r.getScreenHeight();
  const Insets in = insetsOf(r);
  const Box close{in.left + kEdgePad, in.top + kEdgePad, kit::kSlot, kit::kSlot};
  const Box mark{W - in.right - kEdgePad - kit::kSlot, close.y, kit::kSlot, kit::kSlot};
  const int by = H - in.bottom - kBottomPad - kit::kSlot;
  const Box contents{close.x, by, kit::kSlot, kit::kSlot};
  const Box theme{mark.x, by, kit::kSlot, kit::kSlot};
  const int nominalTop = in.top + kTopBand;
  const int nominalBottom = by - kBottomPad;
  if (m.measure || edges.top <= 0) {
    edges.top = snapEdge(r, nominalTop, /*down=*/true, kSnapMax);
    edges.bottom = snapEdge(r, nominalBottom, /*down=*/false, kSnapMax);
  }
  const int topEdge = std::max(edges.top, nominalTop);
  const int bottomEdge = std::min(edges.bottom > 0 ? edges.bottom : nominalBottom, nominalBottom);
  // The page between the bands closes the chrome (first: the buttons win).
  targets.add(Hit::Page, 0, Box{0, topEdge, W, bottomEdge - topEdge});
  r.fillRect(0, 0, W, topEdge, false);
  r.fillRect(0, bottomEdge, W, H - bottomEdge, false);

  // Top: ✕, the title over the chapter, 书签 (a comic has none).
  button(r, close, flat::Glyph::Close, m.focus == 0);
  if (!m.comic) button(r, mark, m.bookmarked ? flat::Glyph::BookmarkOn : flat::Glyph::Bookmark, m.focus == 1);
  targets.add(Hit::Close, 0, Box{0, 0, close.right() + kEdgePad, topEdge});
  if (!m.comic) targets.add(Hit::Bookmark, 0, Box{mark.x - kEdgePad, 0, W - mark.x + kEdgePad, topEdge});
  const int side = close.right() + ui::px(36);
  const bool twoLines = m.chapter && *m.chapter;
  const int lhs = lineH(r, SMALL_FONT_ID);
  if (m.title && *m.title) {
    const std::string t = flat::truncate(r, SMALL_FONT_ID, m.title, W - 2 * side);
    const int ty = twoLines ? close.cy() - lhs : close.cy() - lhs / 2;
    heavyText(r, SMALL_FONT_ID, (W - flat::textWidth(r, SMALL_FONT_ID, t)) / 2, ty, t, true);
  }
  if (twoLines) {
    const std::string c = flat::truncate(r, SMALL_FONT_ID, m.chapter, W - 2 * side);
    flat::drawText(r, SMALL_FONT_ID, (W - flat::textWidth(r, SMALL_FONT_ID, c)) / 2, close.cy(), c);
  }

  // Bottom: 目录, the progress track over its label, Aa (主题与设置). A comic: 跳转 and ⋯ (更多).
  if (m.comic) {
    flat::roundButton(r, contents, flat::Round::Solid, nullptr, flat::Glyph::None);
    jumpIcon(r, contents.cx(), contents.cy(), false);
    if (m.focus == 2) focusDisc(r, contents);
    button(r, theme, flat::Glyph::More, m.focus == 3);
  } else {
    button(r, contents, flat::Glyph::List, m.focus == 2);
    flat::roundButton(r, theme, flat::Round::Solid, nullptr, flat::Glyph::None);
    centred(r, UI_12_FONT_ID, theme.cx(), theme.cy(), "Aa", true, false);
    if (m.focus == 3) focusDisc(r, theme);
  }
  targets.add(Hit::Contents, 0, Box{0, bottomEdge, contents.right() + kEdgePad, H - bottomEdge});
  targets.add(Hit::More, 0, Box{theme.x - kEdgePad, bottomEdge, W - theme.x + kEdgePad, H - bottomEdge});
  const int tx = contents.right() + kTrackGap;
  const int tw = theme.x - kTrackGap - tx;
  const int ty = contents.cy() - kTrackLift;
  if (tw > 0) {
    const int p = std::clamp(m.permille, 0, 1000);
    flat::progressBar(r, tx, ty - kFillH / 2, tw, p, kTrackH, kFillH);
    const int kx = tx + (tw * p + 500) / 1000;
    chrome::fillCircle(r, kx - kKnob / 2, ty - kKnob / 2, kKnob, true);
    targets.add(Hit::Track, 0, Box{tx, ty - ui::px(18), tw, ui::px(30)});
    if (m.pageLabel && *m.pageLabel) {
      const std::string label = flat::truncate(r, SMALL_FONT_ID, m.pageLabel, tw);
      const int lw = flat::textWidth(r, SMALL_FONT_ID, label);
      flat::drawText(r, SMALL_FONT_ID, tx + (tw - lw) / 2, ty + ui::px(12), label);
    }
  }
}

// --- 主题与设置 -------------------------------------------------------------------------------------

void drawThemeSheet(const GfxRenderer& r, const ThemeModel& m, Edges& edges, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth();
  const Box c = sheetBox(r, edges, m.measure);
  // The page above steps back to the chrome (first: everything on the card wins).
  targets.add(Hit::SheetClose, 0, Box{0, 0, W, c.y});
  card(r, c);
  const int left = c.x + kPad, width = c.w - 2 * kPad;
  const int lhSmall = lineH(r, SMALL_FONT_ID), lhTitle = lineH(r, UI_12_FONT_ID);
  int y = c.y + ui::px(10);

  // 主题与设置, the aside, ✕.
  const Box close{c.right() - kPad - kit::kSlot + ui::px(6), y, kit::kSlot, kit::kSlot};
  flat::roundButton(r, close, flat::Round::Ring, nullptr, flat::Glyph::Close);
  if (focused(m.focusHit, m.focusIndex, Hit::SheetClose, 1)) focusDisc(r, close);
  targets.add(Hit::SheetClose, 1, close, 0);
  int tx = left;
  if (m.title && *m.title) {
    heavyText(r, UI_12_FONT_ID, tx, close.cy() - lhTitle / 2, m.title);
    tx += flat::textWidth(r, UI_12_FONT_ID, m.title) + ui::px(12);
  }
  if (m.aside && *m.aside) {
    const std::string a = flat::truncate(r, SMALL_FONT_ID, m.aside, close.x - ui::px(8) - tx);
    flat::drawText(r, SMALL_FONT_ID, tx, close.cy() - lhSmall / 2 + ui::px(2), a);
  }
  y = close.bottom() + ui::px(14);

  // 小 A | 大 A, and the switches: 前光 (or 旋转) | 夜间.
  const int segH = ui::px(46), gap = ui::px(14);
  const int capW = (width - gap) / 2;
  const Box seg{left, y, capW, segH};
  const Box sw{left + capW + gap, y, width - capW - gap, segH};
  const Box parts[4] = {{seg.x, y, seg.w / 2, segH},
                        {seg.x + seg.w / 2, y, seg.w - seg.w / 2, segH},
                        {sw.x, y, sw.w / 2, segH},
                        {sw.x + sw.w / 2, y, sw.w - sw.w / 2, segH}};
  const Hit hits[4] = {Hit::Smaller, Hit::Larger, m.light ? Hit::Light : Hit::Rotate, Hit::Night};
  // 小 A / 大 A black while pressed, the switches while on.
  const bool on[4] = {m.pressed == Hit::Smaller, m.pressed == Hit::Larger, m.light && m.lightOn, m.night};
  chrome::fillCapsule(r, Rect{seg.x, seg.y, seg.w, seg.h}, false);
  chrome::fillCapsule(r, Rect{sw.x, sw.y, sw.w, sw.h}, false);
  const int inset = ui::pick(4, 5);
  for (int i = 0; i < 4; ++i) {
    if (!on[i]) continue;
    const Box p{parts[i].x + inset, parts[i].y + inset, parts[i].w - 2 * inset, parts[i].h - 2 * inset};
    chrome::fillCapsule(r, Rect{p.x, p.y, p.w, p.h}, true);
  }
  chrome::strokeCapsule(r, Rect{seg.x, seg.y, seg.w, seg.h}, kOutline);
  chrome::strokeCapsule(r, Rect{sw.x, sw.y, sw.w, sw.h}, kOutline);
  if (!on[0] && !on[1]) r.fillRect(parts[1].x - 1, y + segH / 4, 2, segH / 2, true);
  if (!on[2] && !on[3]) r.fillRect(parts[3].x - 1, y + segH / 4, 2, segH / 2, true);
  centred(r, SMALL_FONT_ID, parts[0].cx(), parts[0].cy(), "A", true, !on[0]);
  centred(r, UI_12_FONT_ID, parts[1].cx(), parts[1].cy() - ui::px(1), "A", true, !on[1]);
  if (m.light) {
    sun(r, parts[2].cx(), parts[2].cy(), ui::pick(4, 5), ui::pick(4, 5), !on[2]);
  } else {
    flat::iconInSlot(r, icon_cc_r_rotate, parts[2], true);
  }
  moon(r, parts[3].cx(), parts[3].cy(), ui::px(9), !on[3]);
  for (int i = 0; i < 4; ++i) {
    targets.add(hits[i], 0, parts[i], 1);
    if (focused(m.focusHit, m.focusIndex, hits[i])) focusUnderline(r, parts[i]);
  }
  y += segH + ui::px(12);

  // Brightness: small sun, the track, large sun.
  const int brightH = ui::px(36);
  if (m.light) {
    const int cy = y + brightH / 2;
    const int lead = ui::px(30);
    sun(r, left + ui::px(8), cy, ui::pick(3, 4), ui::pick(3, 4));
    sun(r, left + width - ui::px(10), cy, ui::pick(5, 7), ui::pick(5, 7));
    const int t0 = left + lead, t1 = left + width - lead;
    trackAt(r, t0, t1, cy, std::clamp(m.brightness, 0, 100) * 10);
    if (focused(m.focusHit, m.focusIndex, Hit::Brightness)) {
      const int kx = t0 + (t1 - t0) * std::clamp(m.brightness, 0, 100) / 100;
      const int d = ui::px(20) + 2 * (kCursorGap + kCursorW);
      chrome::strokeCircle(r, kx - d / 2, cy - d / 2, d, kCursorW, true);
    }
    targets.add(Hit::Brightness, 0, Box{t0, y, t1 - t0, brightH}, 2);
  }
  y += brightH + ui::px(14);

  // The six tiles: Aa in the theme's weight, its name; a slot never set is dashed.
  const int footH = ui::px(47);
  const int footY = c.bottom() - kPad - footH + ui::px(4);
  const int tileGap = ui::px(11);
  const int tileH = std::min(ui::px(112), (footY - ui::px(14) - y - tileGap) / 2);
  const int tileW = (width - 2 * tileGap) / 3;
  const int tileR = ui::px(16);
  const int sample = m.sampleFont ? m.sampleFont : UI_12_FONT_ID;
  for (int i = 0; i < kThemeTiles; ++i) {
    const Box b{left + (i % 3) * (tileW + tileGap), y + (i / 3) * (tileH + tileGap), tileW, tileH};
    r.fillRoundedRect(b.x, b.y, b.w, b.h, tileR, Color::White);
    if (m.empty[i]) {
      // Dashed: the outline drawn, then every other stretch of it wiped.
      r.drawRoundedRect(b.x, b.y, b.w, b.h, kOutline, tileR, true);
      const int dash = ui::px(7);
      for (int x = b.x + tileR; x < b.right() - tileR; x += 2 * dash) {
        r.fillRect(x + dash, b.y, std::min(dash, b.right() - tileR - x - dash), kOutline, false);
        r.fillRect(x + dash, b.bottom() - kOutline, std::min(dash, b.right() - tileR - x - dash), kOutline, false);
      }
      for (int yy = b.y + tileR; yy < b.bottom() - tileR; yy += 2 * dash) {
        r.fillRect(b.x, yy + dash, kOutline, std::min(dash, b.bottom() - tileR - yy - dash), false);
        r.fillRect(b.right() - kOutline, yy + dash, kOutline, std::min(dash, b.bottom() - tileR - yy - dash), false);
      }
      const int arm = ui::px(11), t = ui::pick(2, 3);
      const int pcy = b.y + b.h * 36 / 100;
      r.fillRect(b.cx() - arm, pcy - t / 2, 2 * arm, t, true);
      r.fillRect(b.cx() - t / 2, pcy - arm, t, 2 * arm, true);
      if (m.names[i]) centred(r, SMALL_FONT_ID, b.cx(), b.y + b.h * 66 / 100, m.names[i], true);
      if (m.emptyHint) centred(r, SMALL_FONT_ID, b.cx(), b.y + b.h * 86 / 100, m.emptyHint);
    } else {
      r.drawRoundedRect(b.x, b.y, b.w, b.h, i == m.theme ? kSelected : kOutline / 2 + 1, tileR, true);
      const int sh = lineH(r, sample);
      const int sw = flat::textWidth(r, sample, "Aa");
      const int sy = b.y + b.h * 46 / 100 - sh / 2;
      flat::drawText(r, sample, b.cx() - sw / 2, sy, "Aa");
      if (m.weight[i]) {
        flat::drawText(r, sample, b.cx() - sw / 2 + 1, sy, "Aa");
        flat::drawText(r, sample, b.cx() - sw / 2 + 2, sy, "Aa");
      }
      if (m.names[i]) {
        const std::string n = flat::truncate(r, SMALL_FONT_ID, m.names[i], b.w - ui::px(12));
        centred(r, SMALL_FONT_ID, b.cx(), b.y + b.h * 80 / 100, n, true);
      }
      // What else it sets: a sun for the light, a moon for night mode, top right.
      int bx = b.right() - ui::px(14);
      const int byy = b.y + ui::px(14);
      if (m.badgeLight[i]) {
        sun(r, bx, byy, ui::pick(3, 4), ui::pick(3, 4));
        bx -= ui::px(20);
      }
      if (m.badgeNight[i]) moon(r, bx, byy, ui::px(6));
      if (i == m.theme && m.edited && m.editedMark) {
        const int ew = flat::textWidth(r, SMALL_FONT_ID, m.editedMark) + ui::px(12);
        const Box tag{b.x + ui::px(6), b.y + ui::px(6), ew, lhSmall};
        r.fillRoundedRect(tag.x, tag.y, tag.w, tag.h, tag.h / 2, Color::Black);
        centred(r, SMALL_FONT_ID, tag.cx(), tag.cy(), m.editedMark, false, false);
      }
    }
    if (focused(m.focusHit, m.focusIndex, Hit::Preset, i)) focusFrame(r, b, tileR);
    targets.add(Hit::Preset, i, b, 3 + i / 3);
  }

  // The split foot: 自定义 | 更多.
  const Box foot{left, footY, width, footH};
  chrome::fillCapsule(r, Rect{foot.x, foot.y, foot.w, foot.h}, false);
  chrome::strokeCapsule(r, Rect{foot.x, foot.y, foot.w, foot.h}, kOutline);
  r.fillRect(foot.cx() - 1, foot.y + foot.h / 4, 2, foot.h / 2, true);
  const Box halves[2] = {{foot.x, foot.y, foot.w / 2, foot.h}, {foot.cx(), foot.y, foot.w - foot.w / 2, foot.h}};
  const char* labels[2] = {m.custom, m.more};
  for (int i = 0; i < 2; ++i) {
    const Box& h = halves[i];
    const std::string label = labels[i] ? labels[i] : "";
    const int lw = flat::textWidth(r, UI_10_FONT_ID, label);
    const int iconW = ui::px(26);
    const int x0 = h.cx() - (iconW + ui::px(8) + lw) / 2;
    if (i == 0) {
      slidersIcon(r, x0 + iconW / 2, h.cy());
    } else {
      flat::moreDots(r, x0 + iconW / 2, h.cy(), true);
    }
    heavyText(r, UI_10_FONT_ID, x0 + iconW + ui::px(8), h.cy() - lineH(r, UI_10_FONT_ID) / 2, label);
    const Hit hit = i == 0 ? Hit::Custom : Hit::MoreMenu;
    targets.add(hit, 0, h, 5);
    if (focused(m.focusHit, m.focusIndex, hit)) focusUnderline(r, Box{h.x + h.w / 4, h.y, h.w / 2, h.h});
  }
}

// --- 自定义 / a slot ------------------------------------------------------------------------------

void drawCustomSheet(const GfxRenderer& r, const CustomModel& m, Edges& edges, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth();
  const Box c = sheetBox(r, edges, false);
  targets.add(Hit::SheetClose, 0, Box{0, 0, W, c.y});
  card(r, c);
  const int left = c.x + kPad, width = c.w - 2 * kPad, right = left + width;
  const int lhSmall = lineH(r, SMALL_FONT_ID), lhTitle = lineH(r, UI_12_FONT_ID), lhBody = lineH(r, UI_10_FONT_ID);
  const int y0 = c.y + ui::px(10);

  // ‹ (or ✕), the title over the subtitle, the action.
  const Box back{left - ui::px(6), y0, kit::kSlot, kit::kSlot};
  flat::roundButton(r, back, flat::Round::Ring, nullptr, m.slot ? flat::Glyph::Close : flat::Glyph::None);
  if (!m.slot) chevronLeft(r, back.cx(), back.cy());
  if (focused(m.focusHit, m.focusIndex, Hit::CustomBack)) focusDisc(r, back);
  targets.add(Hit::CustomBack, 0, back, 0);
  const int actionW = ui::px(80), actionH = ui::px(38);
  const Box action{right - actionW, back.cy() - actionH / 2, actionW, actionH};
  if (m.action && *m.action) {
    pill(r, action, m.action, m.slot, SMALL_FONT_ID);
    if (focused(m.focusHit, m.focusIndex, Hit::CustomAction)) focusFrame(r, action, actionH / 2);
    targets.add(Hit::CustomAction, 0, action, 0);
  }
  const int titleRoom = action.x - back.right() - ui::px(16);
  const int titleCx = (back.right() + action.x) / 2;
  const int titleTop = back.cy() - (lhTitle + lhSmall) / 2;
  if (m.title && *m.title) {
    const std::string t = flat::truncate(r, UI_12_FONT_ID, m.title, titleRoom - (m.slot ? ui::px(22) : 0));
    const int tw = flat::textWidth(r, UI_12_FONT_ID, t);
    const int tx = titleCx - (tw + (m.slot ? ui::px(22) : 0)) / 2;
    heavyText(r, UI_12_FONT_ID, tx, titleTop, t);
    if (m.slot) {
      pencilIcon(r, tx + tw + ui::px(12), titleTop + lhTitle / 2);
      const Box name{tx - ui::px(6), titleTop, tw + ui::px(30), lhTitle};
      targets.add(Hit::CustomName, 0, name, 0);
      if (focused(m.focusHit, m.focusIndex, Hit::CustomName)) focusFrame(r, name, ui::px(6));
    }
  }
  if (m.subtitle && *m.subtitle) {
    const std::string sub = m.subtitle;
    const int restoreW = m.restore ? flat::textWidth(r, SMALL_FONT_ID, m.restore) + ui::px(2) : 0;
    const std::string s = flat::truncate(r, SMALL_FONT_ID, sub, titleRoom - restoreW);
    const int sw = flat::textWidth(r, SMALL_FONT_ID, s);
    const int sx = titleCx - (sw + restoreW) / 2;
    const int sy = titleTop + lhTitle;
    flat::drawText(r, SMALL_FONT_ID, sx, sy, s);
    if (m.restore) {
      const int rx = sx + sw + ui::px(2);
      heavyText(r, SMALL_FONT_ID, rx, sy, m.restore);
      r.fillRect(rx, sy + lhSmall - ui::pick(3, 4), restoreW - ui::px(2), ui::pick(2, 2), true);
      const Box hit{rx - ui::px(8), sy - ui::px(8), restoreW + ui::px(14), lhSmall + ui::px(16)};
      targets.add(Hit::CustomRestore, 0, hit, 0);
      if (focused(m.focusHit, m.focusIndex, Hit::CustomRestore)) focusFrame(r, hit, ui::px(6));
    }
  }

  // 文字 | 排版 | 灯光 | 翻页.
  const Box tabs{left, c.y + ui::px(76), width, ui::px(42)};
  segmented(r, tabs, m.tabs, kCustomTabs, m.tab, SMALL_FONT_ID, targets, Hit::CustomTab, 0, 1, m.focusHit,
            m.focusIndex);

  // The rows: all of a tab on the card, no paging.
  int y = tabs.bottom() + ui::px(8);
  const int rowH = std::min(ui::px(47), (c.bottom() - ui::px(8) - y) / std::max(1, m.rowCount));
  for (int i = 0; i < m.rowCount; ++i) {
    const CustomRow& row = m.rows[i];
    const Box b{left, y, width, rowH};
    const int cy = b.cy();
    const int cursorRow = 2 + i;
    if (row.label) heavyText(r, UI_10_FONT_ID, left, cy - lhBody / 2, row.label);
    const int labelEnd = left + (row.label ? flat::textWidth(r, UI_10_FONT_ID, row.label) : 0) + ui::px(14);
    bool rowFocus = false;
    switch (row.kind) {
      case RowKind::Stepper: {
        const Box s{right - kStepW, cy - kStepH / 2, kStepW, kStepH};
        stepperAt(r, s);
        if (row.value) {
          const std::string v = flat::truncate(r, UI_10_FONT_ID, row.value, s.x - ui::px(14) - labelEnd);
          flat::drawText(r, UI_10_FONT_ID, s.x - ui::px(14) - flat::textWidth(r, UI_10_FONT_ID, v), cy - lhBody / 2, v);
        }
        targets.add(Hit::RowMinus, i, Box{s.x, b.y, s.w / 2, b.h}, cursorRow);
        targets.add(Hit::RowPlus, i, Box{s.cx(), b.y, s.w - s.w / 2, b.h}, cursorRow);
        if (focused(m.focusHit, m.focusIndex, Hit::RowMinus, i)) focusUnderline(r, Box{s.x, s.y, s.w / 2, s.h});
        if (focused(m.focusHit, m.focusIndex, Hit::RowPlus, i)) focusUnderline(r, Box{s.cx(), s.y, s.w / 2, s.h});
        break;
      }
      case RowKind::Toggle:
        toggleAt(r, right, cy, row.on);
        if (row.value) {
          const int vr = right - boboread::kToggleW - ui::px(10);
          const std::string v = flat::truncate(r, SMALL_FONT_ID, row.value, vr - labelEnd);
          flat::drawText(r, SMALL_FONT_ID, vr - flat::textWidth(r, SMALL_FONT_ID, v), cy - lhSmall / 2, v);
        }
        targets.add(Hit::RowToggle, i, b, cursorRow);
        rowFocus = focused(m.focusHit, m.focusIndex, Hit::RowToggle, i);
        break;
      case RowKind::Open: {
        chrome::chevron(r, right, cy);
        if (row.value) {
          const int vr = right - chrome::kChevronWidth - ui::px(8);
          const std::string v = flat::truncate(r, UI_10_FONT_ID, row.value, vr - labelEnd);
          flat::drawText(r, UI_10_FONT_ID, vr - flat::textWidth(r, UI_10_FONT_ID, v), cy - lhBody / 2, v);
        }
        targets.add(Hit::RowOpen, i, b, cursorRow);
        rowFocus = focused(m.focusHit, m.focusIndex, Hit::RowOpen, i);
        break;
      }
      case RowKind::Segmented: {
        const int n = std::clamp(row.segmentCount, 1, 3);
        int segW = n == 2 ? ui::px(150) : ui::px(220);
        segW = std::min(segW, right - labelEnd);
        const Box s{right - segW, cy - ui::px(18), segW, ui::px(36)};
        segmented(r, s, row.segments, n, row.segment, SMALL_FONT_ID, targets, Hit::RowSegment, i * 8, cursorRow,
                  m.focusHit, m.focusIndex);
        break;
      }
      case RowKind::Track: {
        int t0 = std::max(labelEnd, left + ui::px(84));
        int t1 = right - ui::px(70);
        if (row.left) {
          flat::drawText(r, SMALL_FONT_ID, t0, cy - lhSmall / 2, row.left);
          t0 += flat::textWidth(r, SMALL_FONT_ID, row.left) + ui::px(12);
        }
        if (row.right) {
          const int rw = flat::textWidth(r, SMALL_FONT_ID, row.right);
          flat::drawText(r, SMALL_FONT_ID, t1 - rw, cy - lhSmall / 2, row.right);
          t1 -= rw + ui::px(12);
        }
        trackAt(r, t0, t1, cy, row.permille);
        if (row.value) {
          flat::drawText(r, UI_10_FONT_ID, right - flat::textWidth(r, UI_10_FONT_ID, row.value), cy - lhBody / 2,
                         row.value);
        }
        targets.add(Hit::RowTrack, i, Box{t0, b.y, t1 - t0, b.h}, cursorRow);
        if (focused(m.focusHit, m.focusIndex, Hit::RowTrack, i)) {
          const int kx = t0 + (t1 - t0) * std::clamp(row.permille, 0, 1000) / 1000;
          const int d = ui::px(20) + 2 * (kCursorGap + kCursorW);
          chrome::strokeCircle(r, kx - d / 2, cy - d / 2, d, kCursorW, true);
        }
        break;
      }
    }
    if (rowFocus) r.drawRoundedRect(b.x - ui::px(6), b.y + 2, b.w + ui::px(12), b.h - 4, kCursorW, ui::px(10), true);
    if (i + 1 < m.rowCount) r.fillRect(left, b.bottom() - 1, width, kHair, true);
    y += rowH;
  }
  if (m.note && *m.note) {
    const auto lines = flat::wrap(r, SMALL_FONT_ID, m.note, width, 2, true);
    int ny = std::max(y + ui::px(12), c.bottom() - ui::px(14) - static_cast<int>(lines.size()) * lhSmall);
    for (const auto& l : lines) {
      flat::drawText(r, SMALL_FONT_ID, left + (width - flat::textWidth(r, SMALL_FONT_ID, l)) / 2, ny, l);
      ny += lhSmall;
    }
  }
}

// --- 目录 ----------------------------------------------------------------------------------------
namespace {
constexpr int kTocRowH = ui::px(46);
constexpr int kTocRow2H = ui::px(80);
constexpr int kTocFootH = ui::px(62);
constexpr int kPagerH = ui::px(40);
Box gTocRows[kTocRows];

int tocRowHeight(const GfxRenderer& r, const TocModel& m, const TocRow& row, const int width) {
  if (m.kind == TocKind::Chapters) return kTocRowH;
  if (m.kind == TocKind::Bookmarks) return kTocRow2H;
  const int lh = lineH(r, UI_10_FONT_ID), lhs = lineH(r, SMALL_FONT_ID);
  const int lines = static_cast<int>(flat::wrap(r, UI_10_FONT_ID, row.title ? row.title : "", width - ui::px(16), 4).size());
  return ui::px(12) + lines * lh + (row.thought ? lhs + ui::px(10) : 0) + lhs + ui::px(14);
}
}  // namespace

Box tocRowBox(const int row) { return row >= 0 && row < kTocRows ? gTocRows[row] : Box{}; }

int drawTocCard(const GfxRenderer& r, const TocModel& m, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth();
  const Insets in = insetsOf(r);
  const Box s = screenBox(r);
  const Box c{s.x, in.top + ui::px(46), s.w, s.bottom() - in.top - ui::px(46)};
  targets.add(Hit::TocClose, 0, Box{0, 0, W, c.y});
  card(r, c);
  const int left = c.x + kPad, width = c.w - 2 * kPad, right = left + width;
  const int lhSmall = lineH(r, SMALL_FONT_ID), lhTitle = lineH(r, UI_12_FONT_ID), lhBody = lineH(r, UI_10_FONT_ID);

  // ✕ (or 全选), the book over where the reader is, 编辑 / 完成.
  const Box close{left - ui::px(6), c.y + ui::px(10), kit::kSlot, kit::kSlot};
  if (m.leftAction) {
    const int lw = flat::textWidth(r, UI_10_FONT_ID, m.leftAction);
    heavyText(r, UI_10_FONT_ID, left, close.cy() - lhBody / 2, m.leftAction);
    const Box hit{left - ui::px(8), close.y, lw + ui::px(16), close.h};
    targets.add(Hit::TocSelectAll, 0, hit, 0);
    if (focused(m.focusHit, m.focusIndex, Hit::TocSelectAll)) focusFrame(r, hit, ui::px(8));
  } else {
    flat::roundButton(r, close, flat::Round::Ring, nullptr, flat::Glyph::Close);
    targets.add(Hit::TocClose, 1, close, 0);
    if (focused(m.focusHit, m.focusIndex, Hit::TocClose, 1)) focusDisc(r, close);
  }
  int actionW = 0;
  if (m.rightAction) {
    actionW = flat::textWidth(r, UI_10_FONT_ID, m.rightAction);
    heavyText(r, UI_10_FONT_ID, right - actionW, close.cy() - lhBody / 2, m.rightAction, true);
    if (m.editing) heavyText(r, UI_10_FONT_ID, right - actionW + 1, close.cy() - lhBody / 2, m.rightAction, true);
    const Box hit{right - actionW - ui::px(8), close.y, actionW + ui::px(16), close.h};
    targets.add(Hit::TocEdit, 0, hit, 0);
    if (focused(m.focusHit, m.focusIndex, Hit::TocEdit)) focusFrame(r, hit, ui::px(8));
  }
  const int room = width - 2 * std::max(kit::kSlot, actionW + ui::px(16));
  const int titleTop = close.cy() - (lhTitle + lhSmall) / 2;
  if (m.title) centred(r, UI_12_FONT_ID, c.cx(), titleTop + lhTitle / 2, flat::truncate(r, UI_12_FONT_ID, m.title, room), true);
  if (m.subtitle) {
    centred(r, SMALL_FONT_ID, c.cx(), titleTop + lhTitle + lhSmall / 2, flat::truncate(r, SMALL_FONT_ID, m.subtitle, room));
  }

  // 章节 | 书签 | 笔记.
  const Box tabs{left, c.y + ui::px(86), width, ui::px(46)};
  segmented(r, tabs, m.tabs, m.tabCount, m.tab, UI_10_FONT_ID, targets, Hit::TocTab, 0, 1, m.focusHit, m.focusIndex);

  // The foot: where the reader is along the book and 跳转 (editing: delete what is ticked).
  const int footTop = c.bottom() - kTocFootH;
  if (m.editing) {
    const Box del{left, footTop + ui::px(10), width, ui::px(46)};
    if (m.deleteLabel) {
      chrome::fillCapsule(r, Rect{del.x, del.y, del.w, del.h}, true);
      const int lw = flat::textWidth(r, UI_10_FONT_ID, m.deleteLabel);
      const Box icon{del.cx() - (ui::px(28) + lw) / 2, del.y, ui::px(24), del.h};
      flat::iconInSlot(r, icon_rmenu_trash, icon, false);
      heavyText(r, UI_10_FONT_ID, icon.right() + ui::px(4), del.cy() - lhBody / 2, m.deleteLabel, true, false);
      targets.add(Hit::TocDelete, 0, del, 20);
      if (focused(m.focusHit, m.focusIndex, Hit::TocDelete)) focusFrame(r, del, del.h / 2);
    }
  } else {
    r.fillRect(left, footTop, width, kHair, true);
    const int cy = footTop + kTocFootH / 2;
    int t0 = left;
    if (m.percent) {
      heavyText(r, UI_10_FONT_ID, left, cy - lhBody / 2, m.percent);
      t0 += flat::textWidth(r, UI_10_FONT_ID, "100%") + ui::px(12);
    }
    const int jumpW = ui::px(84), jumpH = ui::px(38);
    const Box jump{right - jumpW, cy - jumpH / 2, jumpW, jumpH};
    const int t1 = jump.x - ui::px(16);
    trackAt(r, t0, t1, cy, m.permille);
    targets.add(Hit::TocTrack, 0, Box{t0, footTop + 2, t1 - t0, kTocFootH - 4}, 20);
    if (focused(m.focusHit, m.focusIndex, Hit::TocTrack)) {
      const int kx = t0 + (t1 - t0) * std::clamp(m.permille, 0, 1000) / 1000;
      const int d = ui::px(20) + 2 * (kCursorGap + kCursorW);
      chrome::strokeCircle(r, kx - d / 2, cy - d / 2, d, kCursorW, true);
    }
    if (m.jump) {
      pill(r, jump, m.jump, false, SMALL_FONT_ID);
      targets.add(Hit::TocJump, 0, jump, 20);
      if (focused(m.focusHit, m.focusIndex, Hit::TocJump)) focusFrame(r, jump, jump.h / 2);
    }
  }

  // The list: from under the tabs to the foot (a pager over the foot when there is more than one screen).
  const bool pager = m.pages > 1;
  const int listTop = tabs.bottom() + ui::px(12);
  const int listBottom = footTop - ui::px(4) - (pager || m.hint ? kPagerH : 0);
  int y = listTop;
  int drawn = 0;
  for (int i = 0; i < kTocRows; ++i) gTocRows[i] = Box{};

  if (m.addLabel) {
    const int h = kTocRowH + ui::px(6);
    const Box b{left, y, width, h};
    const int d = ui::px(26);
    chrome::fillCircle(r, left, b.cy() - d / 2, d, false);
    chrome::strokeCircle(r, left, b.cy() - d / 2, d, kOutline, true);
    const int arm = ui::px(7), t = ui::pick(2, 3);
    r.fillRect(left + d / 2 - arm, b.cy() - t / 2, 2 * arm, t, true);
    if (!m.addRemoves) r.fillRect(left + d / 2 - t / 2, b.cy() - arm, t, 2 * arm, true);
    heavyText(r, UI_10_FONT_ID, left + d + ui::px(12), b.cy() - lhBody / 2, m.addLabel);
    if (m.addValue) flat::drawText(r, SMALL_FONT_ID, right - flat::textWidth(r, SMALL_FONT_ID, m.addValue), b.cy() - lhSmall / 2, m.addValue);
    r.fillRect(left, b.bottom() - 1, width, kHair, true);
    targets.add(Hit::TocAdd, 0, b, 2);
    if (focused(m.focusHit, m.focusIndex, Hit::TocAdd)) r.drawRoundedRect(b.x - ui::px(8), b.y + 2, b.w + ui::px(16), b.h - 4, kCursorW, ui::px(10), true);
    y += h;
  }

  if (m.rowCount == 0 && m.empty) {
    const auto lines = flat::wrap(r, UI_10_FONT_ID, m.empty, width - ui::px(40), 3, true);
    int ey = (y + listBottom) / 2 - static_cast<int>(lines.size()) * lhBody / 2;
    for (const auto& l : lines) {
      centred(r, UI_10_FONT_ID, c.cx(), ey + lhBody / 2, l);
      ey += lhBody;
    }
  }

  for (int i = 0; i < m.rowCount && i < kTocRows; ++i) {
    const TocRow& row = m.rows[i];
    const int h = tocRowHeight(r, m, row, width);
    if (y + h > listBottom && i > 0) break;
    const Box b{left, y, width, h};
    gTocRows[i] = b;
    const bool rowFocus = focused(m.focusHit, m.focusIndex, Hit::TocRow, i);
    if (m.kind == TocKind::Chapters) {
      const bool inv = row.current;
      if (inv) r.fillRoundedRect(b.x - ui::px(10), b.y + ui::px(3), b.w + ui::px(20), b.h - ui::px(6), ui::px(14), Color::Black);
      const int indent = std::min<int>(row.level, 3) * ui::px(24);
      const int valueW = row.value ? flat::textWidth(r, SMALL_FONT_ID, row.value) + ui::px(12) : 0;
      if (row.title) {
        const std::string t = flat::truncate(r, UI_10_FONT_ID, row.title, width - indent - valueW);
        heavyText(r, UI_10_FONT_ID, left + indent, b.cy() - lhBody / 2, t, row.level == 0, !inv);
      }
      if (row.value) flat::drawText(r, SMALL_FONT_ID, right - flat::textWidth(r, SMALL_FONT_ID, row.value), b.cy() - lhSmall / 2, row.value, !inv);
      if (row.chevron) chrome::chevron(r, right, b.cy(), !inv);
      const bool nextCurrent = i + 1 < m.rowCount && m.rows[i + 1].current;
      if (!inv && !nextCurrent && i + 1 < m.rowCount) r.fillRect(left + indent, b.bottom() - 1, width - indent, kHair, true);
    } else if (m.kind == TocKind::Bookmarks) {
      int x = left;
      if (m.editing) {
        const int d = ui::px(24);
        if (row.selected) {
          chrome::fillCircle(r, left, b.cy() - d / 2, d, true);
          checkMark(r, left + d / 2, b.cy(), d, false);
        } else {
          chrome::strokeCircle(r, left, b.cy() - d / 2, d, kOutline, true);
        }
        x += d + ui::px(16);
      } else {
        flat::iconInSlot(r, icon_rmenu_bookmark_on, Box{left - ui::px(4), b.y + ui::px(8), ui::px(28), lhBody}, true);
        x += ui::px(30);
      }
      const int valueW = row.value ? flat::textWidth(r, SMALL_FONT_ID, row.value) + ui::px(12) : 0;
      const int top = b.y + (b.h - lhBody - lhSmall - ui::px(6)) / 2;
      if (row.title) heavyText(r, UI_10_FONT_ID, x, top, flat::truncate(r, UI_10_FONT_ID, row.title, right - x - valueW));
      if (row.sub) flat::drawText(r, SMALL_FONT_ID, x, top + lhBody + ui::px(6), flat::truncate(r, SMALL_FONT_ID, row.sub, right - x));
      if (row.value) flat::drawText(r, SMALL_FONT_ID, right - flat::textWidth(r, SMALL_FONT_ID, row.value), top + (lhBody - lhSmall) / 2, row.value);
      if (i + 1 < m.rowCount) r.fillRect(x, b.bottom() - 1, right - x, kHair, true);
    } else {
      // 笔记: the quote behind a bar, the thought under it, then where it is.
      int ny = b.y + ui::px(8);
      const auto lines = flat::wrap(r, UI_10_FONT_ID, row.title ? row.title : "", width - ui::px(16), 4);
      r.fillRect(left, ny + ui::px(3), ui::pick(3, 4), static_cast<int>(lines.size()) * lhBody - ui::px(6), true);
      for (const auto& l : lines) {
        flat::drawText(r, UI_10_FONT_ID, left + ui::px(16), ny, l);
        ny += lhBody;
      }
      if (row.thought) {
        ny += ui::px(6);
        const char* tag = "想法";
        const int tw = flat::textWidth(r, SMALL_FONT_ID, tag) + ui::px(14);
        r.fillRoundedRect(left + ui::px(16), ny, tw, lhSmall, lhSmall / 2, Color::Black);
        centred(r, SMALL_FONT_ID, left + ui::px(16) + tw / 2, ny + lhSmall / 2, tag, false, false);
        heavyText(r, SMALL_FONT_ID, left + ui::px(16) + tw + ui::px(8), ny,
                  flat::truncate(r, SMALL_FONT_ID, row.thought, width - tw - ui::px(28)));
        ny += lhSmall;
      }
      ny += ui::px(4);
      if (row.sub) flat::drawText(r, SMALL_FONT_ID, left + ui::px(16), ny, flat::truncate(r, SMALL_FONT_ID, row.sub, width - ui::px(16)));
      if (i + 1 < m.rowCount) r.fillRect(left, b.bottom() - 1, width, kHair, true);
    }
    if (rowFocus) r.drawRoundedRect(b.x - ui::px(10), b.y + 1, b.w + ui::px(20), b.h - 2, kCursorW, ui::px(14), true);
    targets.add(Hit::TocRow, i, b, 3 + i);
    y += h;
    ++drawn;
  }

  // The pager (or the hint) over the foot.
  const int py = listBottom;
  if (pager) {
    char label[24];
    snprintf(label, sizeof(label), "%d / %d", m.page + 1, m.pages);
    const int lw = flat::textWidth(r, SMALL_FONT_ID, label);
    flat::drawText(r, SMALL_FONT_ID, c.cx() - lw / 2, py + (kPagerH - lhSmall) / 2, label);
    const int arm = ui::px(7), t = ui::pick(2, 3);
    const Box up{c.cx() - lw / 2 - ui::px(64), py, ui::px(56), kPagerH};
    const Box down{c.cx() + lw / 2 + ui::px(8), py, ui::px(56), kPagerH};
    if (m.earlierPages) {
      r.drawLine(up.cx() - arm, up.cy() + arm / 2, up.cx(), up.cy() - arm / 2, t, true);
      r.drawLine(up.cx(), up.cy() - arm / 2, up.cx() + arm, up.cy() + arm / 2, t, true);
      targets.add(Hit::TocPage, -1, up, 19);
      if (focused(m.focusHit, m.focusIndex, Hit::TocPage, -1)) focusFrame(r, up, ui::px(10));
    }
    if (m.morePages) {
      r.drawLine(down.cx() - arm, down.cy() - arm / 2, down.cx(), down.cy() + arm / 2, t, true);
      r.drawLine(down.cx(), down.cy() + arm / 2, down.cx() + arm, down.cy() - arm / 2, t, true);
      targets.add(Hit::TocPage, 1, down, 19);
      if (focused(m.focusHit, m.focusIndex, Hit::TocPage, 1)) focusFrame(r, down, ui::px(10));
    }
  } else if (m.hint && m.rowCount > 0) {
    centred(r, SMALL_FONT_ID, c.cx(), py + kPagerH / 2, flat::truncate(r, SMALL_FONT_ID, m.hint, width));
  }
  return drawn;
}

// --- A held row's menu ---------------------------------------------------------------------------

void drawMenuCard(const GfxRenderer& r, const MenuModel& m, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth(), H = r.getScreenHeight();
  const int lhSmall = lineH(r, SMALL_FONT_ID), lhBody = lineH(r, UI_10_FONT_ID);
  targets.add(Hit::MenuDismiss, 0, Box{0, 0, W, H});
  // The row, lifted.
  const Box lift{m.row.x - ui::px(12), m.row.y - ui::px(4), m.row.w + ui::px(24), m.row.h + ui::px(8)};
  card(r, lift, ui::px(18));
  const int x = m.row.x + ui::px(30);
  const int top = m.row.y + (m.row.h - lhBody - lhSmall - ui::px(6)) / 2;
  flat::iconInSlot(r, icon_rmenu_bookmark_on, Box{m.row.x - ui::px(4), m.row.y + ui::px(8), ui::px(28), lhBody}, true);
  const int valueW = m.value ? flat::textWidth(r, SMALL_FONT_ID, m.value) + ui::px(12) : 0;
  if (m.title) heavyText(r, UI_10_FONT_ID, x, top, flat::truncate(r, UI_10_FONT_ID, m.title, m.row.right() - x - valueW));
  if (m.sub) flat::drawText(r, SMALL_FONT_ID, x, top + lhBody + ui::px(6), flat::truncate(r, SMALL_FONT_ID, m.sub, m.row.right() - x));
  if (m.value) flat::drawText(r, SMALL_FONT_ID, m.row.right() - flat::textWidth(r, SMALL_FONT_ID, m.value), top + (lhBody - lhSmall) / 2, m.value);
  // The menu: under the row, or above it when there is no room.
  const int itemH = ui::px(51), mw = std::min(ui::px(286), lift.w);
  const int mh = m.itemCount * itemH;
  int my = lift.bottom() + ui::px(10);
  if (my + mh > H - ui::px(10)) my = std::max(ui::px(10), lift.y - ui::px(10) - mh);
  const Box menu{lift.x, my, mw, mh};
  card(r, menu, ui::px(18));
  for (int i = 0; i < m.itemCount; ++i) {
    const Box b{menu.x, menu.y + i * itemH, menu.w, itemH};
    if (m.items[i]) heavyText(r, UI_10_FONT_ID, b.x + ui::px(20), b.cy() - lhBody / 2, m.items[i], true);
    if (i == m.danger && m.items[i]) heavyText(r, UI_10_FONT_ID, b.x + ui::px(21), b.cy() - lhBody / 2, m.items[i], true);
    const int ix = b.right() - ui::px(30);
    if (i == m.danger) {
      flat::iconInSlot(r, icon_rmenu_trash, Box{ix - ui::px(14), b.y, ui::px(28), b.h}, true);
    } else if (i == 0) {
      jumpIcon(r, ix, b.cy());
    } else {
      pencilIcon(r, ix, b.cy());
    }
    if (i + 1 < m.itemCount) r.fillRect(b.x + ui::px(20), b.bottom() - 1, b.w - ui::px(20), kHair, true);
    if (focused(m.focusHit, m.focusIndex, Hit::MenuItem, i)) {
      r.drawRoundedRect(b.x + 3, b.y + 3, b.w - 6, b.h - 6, kCursorW, ui::px(12), true);
    }
    targets.add(Hit::MenuItem, i, b, i);
  }
}

// --- 跳转到 ---------------------------------------------------------------------------------------

void drawJumpCard(const GfxRenderer& r, const JumpModel& m, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth(), H = r.getScreenHeight();
  const int lhSmall = lineH(r, SMALL_FONT_ID), lhTitle = lineH(r, UI_12_FONT_ID);
  targets.add(Hit::JumpCancel, 1, Box{0, 0, W, H});  // the frosted rest
  const int w = std::min(W - 2 * ui::px(44), ui::px(400));
  const int keyW = ui::px(100), keyH = ui::px(51), keyGapX = ui::px(11), keyGapY = ui::px(10);
  const int h = ui::px(30) + lhTitle + ui::px(118) + lhSmall + ui::px(58) + lhSmall + 4 * keyH + 3 * keyGapY +
                ui::px(26) + ui::px(46) + ui::px(20);
  const Box c{(W - w) / 2, std::max(ui::px(10), (H - h) / 2), w, h};
  card(r, c);
  int y = c.y + ui::px(22);
  centred(r, UI_12_FONT_ID, c.cx(), y + lhTitle / 2, m.title ? m.title : "", true);
  y += lhTitle + ui::px(12);

  // The percent between − and +.
  const int numH = ui::px(80);
  const Box minus{c.x + ui::px(20), y + numH / 2 - kit::kSlot / 2, kit::kSlot, kit::kSlot};
  const Box plus{c.right() - ui::px(20) - kit::kSlot, minus.y, kit::kSlot, kit::kSlot};
  for (const Box* b : {&minus, &plus}) {
    flat::roundButton(r, *b, flat::Round::Ring, nullptr, flat::Glyph::None);
    const int arm = ui::px(9), t = ui::pick(2, 3);
    r.fillRect(b->cx() - arm, b->cy() - t / 2, 2 * arm, t, true);
    if (b == &plus) r.fillRect(b->cx() - t / 2, b->cy() - arm, t, 2 * arm, true);
  }
  targets.add(Hit::JumpMinus, 0, minus, 0);
  targets.add(Hit::JumpPlus, 0, plus, 0);
  if (focused(m.focusHit, m.focusIndex, Hit::JumpMinus)) focusDisc(r, minus);
  if (focused(m.focusHit, m.focusIndex, Hit::JumpPlus)) focusDisc(r, plus);
  // A comic's card: a page number, the track over the pages.
  const bool paged = m.pages > 0;
  char num[12];
  if (paged) {
    snprintf(num, sizeof(num), "%d", std::clamp(m.page, 0, m.pages));
  } else {
    snprintf(num, sizeof(num), "%d%%", std::clamp(m.percent, 0, 100));
  }
  const int nw = flat::textWidth(r, DIGITS_STAT_FONT_ID, num);
  flat::drawText(r, DIGITS_STAT_FONT_ID, c.cx() - nw / 2, y + (numH - lineH(r, DIGITS_STAT_FONT_ID)) / 2, num);
  y += numH + ui::px(6);
  if (m.lands) centred(r, SMALL_FONT_ID, c.cx(), y + lhSmall / 2, flat::truncate(r, SMALL_FONT_ID, m.lands, w - ui::px(40)));
  y += lhSmall + ui::px(20);

  // The track, and where the reader is now.
  const int t0 = c.x + ui::px(37), t1 = c.right() - ui::px(37);
  const int at = !paged ? std::clamp(m.percent, 0, 100) * 10
                 : m.pages > 1 ? (std::clamp(m.page, 1, m.pages) - 1) * 1000 / (m.pages - 1)
                               : 0;
  trackAt(r, t0, t1, y, at);
  targets.add(Hit::JumpTrack, 0, Box{t0, y - ui::px(16), t1 - t0, ui::px(32)}, 1);
  if (focused(m.focusHit, m.focusIndex, Hit::JumpTrack)) focusFrame(r, Box{t0, y - ui::px(12), t1 - t0, ui::px(24)}, ui::px(12));
  const int nx = t0 + (t1 - t0) * std::clamp(m.currentPermille, 0, 1000) / 1000;
  r.fillRect(nx - 1, y + ui::px(12), ui::pick(2, 3), ui::px(9), true);
  if (m.currentLabel) {
    const int lw = flat::textWidth(r, SMALL_FONT_ID, m.currentLabel);
    flat::drawText(r, SMALL_FONT_ID, std::clamp(nx - lw / 2, c.x + ui::px(10), c.right() - ui::px(10) - lw), y + ui::px(22), m.currentLabel);
  }
  y += ui::px(38) + lhSmall;

  // The keys: 1-9, 清空 0 ⌫.
  const int kx0 = c.cx() - (3 * keyW + 2 * keyGapX) / 2;
  for (int i = 0; i < 12; ++i) {
    const Box b{kx0 + (i % 3) * (keyW + keyGapX), y + (i / 3) * (keyH + keyGapY), keyW, keyH};
    r.fillRoundedRect(b.x, b.y, b.w, b.h, ui::px(14), Color::White);
    r.drawRoundedRect(b.x, b.y, b.w, b.h, kOutline, ui::px(14), true);
    const int key = i < 9 ? i + 1 : i == 9 ? 10 : i == 10 ? 0 : 11;
    if (key <= 9) {
      char d[2] = {static_cast<char>('0' + key), 0};
      centred(r, UI_12_FONT_ID, b.cx(), b.cy(), d, false);
    } else if (key == 10) {
      centred(r, SMALL_FONT_ID, b.cx(), b.cy(), m.clear ? m.clear : "", true);
    } else {
      // ⌫: a left-pointing tag with a cross.
      const int a = ui::px(10), t = ui::pick(2, 3);
      r.drawLine(b.cx() - a - ui::px(6), b.cy(), b.cx() - a, b.cy() - a, t, true);
      r.drawLine(b.cx() - a - ui::px(6), b.cy(), b.cx() - a, b.cy() + a, t, true);
      r.fillRect(b.cx() - a, b.cy() - a, 2 * a + ui::px(4), t, true);
      r.fillRect(b.cx() - a, b.cy() + a - t + 1, 2 * a + ui::px(4), t, true);
      r.fillRect(b.cx() + a + ui::px(4) - t + 1, b.cy() - a, t, 2 * a, true);
      r.drawLine(b.cx() - ui::px(3), b.cy() - ui::px(5), b.cx() + ui::px(7), b.cy() + ui::px(5), t, true);
      r.drawLine(b.cx() + ui::px(7), b.cy() - ui::px(5), b.cx() - ui::px(3), b.cy() + ui::px(5), t, true);
    }
    targets.add(Hit::JumpKey, key, b, 2 + i / 3);
    if (focused(m.focusHit, m.focusIndex, Hit::JumpKey, key)) focusFrame(r, b, ui::px(14));
  }
  y += 4 * keyH + 3 * keyGapY + ui::px(26);

  // 取消 | 跳转.
  const int bw = (w - ui::px(17) * 2 - ui::px(12)) / 2;
  const Box cancel{c.x + ui::px(17), y, bw, ui::px(46)};
  const Box go{cancel.right() + ui::px(12), y, bw, ui::px(46)};
  pill(r, cancel, m.cancel, false);
  pill(r, go, m.go, true);
  targets.add(Hit::JumpCancel, 0, cancel, 6);
  targets.add(Hit::JumpGo, 0, go, 6);
  if (focused(m.focusHit, m.focusIndex, Hit::JumpCancel)) focusFrame(r, cancel, cancel.h / 2);
  if (focused(m.focusHit, m.focusIndex, Hit::JumpGo)) focusFrame(r, go, go.h / 2);
}

// --- A confirm card ------------------------------------------------------------------------------

void drawAlertCard(const GfxRenderer& r, const AlertModel& m, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth(), H = r.getScreenHeight();
  const int lhSmall = lineH(r, UI_10_FONT_ID), lhTitle = lineH(r, UI_12_FONT_ID);
  const int w = std::min(W - 2 * ui::px(66), ui::px(360));
  const auto lines = m.message ? flat::wrap(r, UI_10_FONT_ID, m.message, w - ui::px(48), 3, true)
                               : std::vector<std::string>{};
  const int h = ui::px(30) + lhTitle + ui::px(12) + static_cast<int>(lines.size()) * lhSmall + ui::px(24) + ui::px(46) +
                ui::px(18);
  const Box c{(W - w) / 2, (H - h) / 2, w, h};
  card(r, c);
  int y = c.y + ui::px(26);
  if (m.title) centred(r, UI_12_FONT_ID, c.cx(), y + lhTitle / 2, flat::truncate(r, UI_12_FONT_ID, m.title, w - ui::px(32)), true);
  y += lhTitle + ui::px(12);
  for (const auto& l : lines) {
    centred(r, UI_10_FONT_ID, c.cx(), y + lhSmall / 2, l);
    y += lhSmall;
  }
  y += ui::px(24);
  const int n = std::clamp(m.buttonCount, 1, 2);
  const int gap = ui::px(12), side = ui::px(17);
  const int bw = (w - 2 * side - (n - 1) * gap) / n;
  for (int i = 0; i < n; ++i) {
    const Box b{c.x + side + i * (bw + gap), y, bw, ui::px(46)};
    pill(r, b, m.buttons[i], i == n - 1);
    targets.add(Hit::AlertButton, i, b, 0);
    if (focused(m.focusHit, m.focusIndex, Hit::AlertButton, i)) focusFrame(r, b, b.h / 2);
  }
}

// --- 更多 ----------------------------------------------------------------------------------------

void drawMoreCard(const GfxRenderer& r, const MoreModel& m, Targets& targets) {
  targets.clear();
  const int W = r.getScreenWidth();
  const int lhSmall = lineH(r, SMALL_FONT_ID), lhTitle = lineH(r, UI_12_FONT_ID), lhBody = lineH(r, UI_10_FONT_ID);
  const Box s = screenBox(r);
  const int rowH = ui::px(44), groupGap = ui::px(13), tileH = ui::px(84);
  int groups = 0;
  for (int i = 0; i < m.rowCount; ++i) groups += i == 0 || m.rows[i].group != m.rows[i - 1].group;
  const int contentH = ui::px(10) + kit::kSlot + ui::px(12) + (m.tileCount ? tileH + ui::px(16) : 0) + m.rowCount * rowH +
                       groups * groupGap + ui::px(8);
  const int top = std::max(s.y + ui::px(20), s.bottom() - contentH);
  const Box c{s.x, top, s.w, s.bottom() - top};
  targets.add(Hit::MoreClose, 0, Box{0, 0, W, c.y});
  card(r, c);
  const int left = c.x + kPad, width = c.w - 2 * kPad, right = left + width;

  // ‹, 更多, ✕.
  const Box back{left - ui::px(6), c.y + ui::px(10), kit::kSlot, kit::kSlot};
  const Box close{right - kit::kSlot + ui::px(6), back.y, kit::kSlot, kit::kSlot};
  flat::roundButton(r, back, flat::Round::Ring, nullptr, flat::Glyph::None);
  chevronLeft(r, back.cx(), back.cy());
  flat::roundButton(r, close, flat::Round::Ring, nullptr, flat::Glyph::Close);
  targets.add(Hit::MoreBack, 0, back, 0);
  targets.add(Hit::MoreClose, 1, close, 0);
  if (focused(m.focusHit, m.focusIndex, Hit::MoreBack)) focusDisc(r, back);
  if (focused(m.focusHit, m.focusIndex, Hit::MoreClose, 1)) focusDisc(r, close);
  if (m.title) centred(r, UI_12_FONT_ID, c.cx(), back.cy(), m.title, true);
  int y = back.bottom() + ui::px(12);

  // The square tiles.
  if (m.tileCount) {
    const int gap = ui::px(10);
    const int tw = (width - (m.tileCount - 1) * gap) / m.tileCount;
    for (int i = 0; i < m.tileCount; ++i) {
      const MoreTile& t = m.tiles[i];
      const Box b{left + i * (tw + gap), y, tw, tileH};
      if (t.on) {
        r.fillRoundedRect(b.x, b.y, b.w, b.h, ui::px(16), Color::Black);
      } else {
        r.fillRoundedRect(b.x, b.y, b.w, b.h, ui::px(16), Color::White);
        r.drawRoundedRect(b.x, b.y, b.w, b.h, kOutline, ui::px(16), true);
      }
      const Box icon{b.x, b.y + ui::px(10), b.w, ui::px(36)};
      if (!t.on) drawMoreIcon(r, t.icon, icon);
      if (t.on) flat::iconInSlot(r, iconFor(t.icon), icon, false);
      if (t.label) centred(r, SMALL_FONT_ID, b.cx(), b.bottom() - ui::px(10) - lhSmall / 2, flat::truncate(r, SMALL_FONT_ID, t.label, b.w - ui::px(8)), true, !t.on);
      targets.add(Hit::MoreTile, i, b, 1);
      if (focused(m.focusHit, m.focusIndex, Hit::MoreTile, i)) focusFrame(r, b, ui::px(16));
    }
    y += tileH + ui::px(16);
  }

  // The grouped rows, each group in its own framed block.
  for (int i = 0; i < m.rowCount;) {
    int j = i;
    while (j < m.rowCount && m.rows[j].group == m.rows[i].group) ++j;
    const Box block{left, y, width, (j - i) * rowH};
    r.fillRoundedRect(block.x, block.y, block.w, block.h, ui::px(16), Color::White);
    r.drawRoundedRect(block.x, block.y, block.w, block.h, kOutline, ui::px(16), true);
    for (int k = i; k < j; ++k) {
      const MoreRow& row = m.rows[k];
      const Box b{block.x, block.y + (k - i) * rowH, block.w, rowH};
      const int inL = b.x + ui::px(17), inR = b.right() - ui::px(14);
      if (row.label) {
        heavyText(r, UI_10_FONT_ID, inL, b.cy() - lhBody / 2, row.label, true);
        if (row.strong) heavyText(r, UI_10_FONT_ID, inL + 1, b.cy() - lhBody / 2, row.label, true);
      }
      if (row.kind == RowKind::Toggle) {
        toggleAt(r, inR, b.cy(), row.on);
      } else if (row.icon != MoreIcon::None) {
        drawMoreIcon(r, row.icon, Box{inR - ui::px(28), b.y, ui::px(28), b.h});
      } else if (row.kind == RowKind::Open) {
        chrome::chevron(r, inR, b.cy());
        if (row.value) {
          const int vr = inR - chrome::kChevronWidth - ui::px(8);
          flat::drawText(r, UI_10_FONT_ID, vr - flat::textWidth(r, UI_10_FONT_ID, row.value), b.cy() - lhBody / 2, row.value);
        }
      }
      if (k + 1 < j) r.fillRect(inL, b.bottom() - 1, b.right() - inL, kHair, true);
      if (focused(m.focusHit, m.focusIndex, Hit::MoreRow, k)) {
        r.drawRoundedRect(b.x + 3, b.y + 3, b.w - 6, b.h - 6, kCursorW, ui::px(12), true);
      }
      targets.add(Hit::MoreRow, k, b, 2 + k);
    }
    y = block.bottom() + groupGap;
    i = j;
  }
  (void)lhTitle;
}

}  // namespace readerchrome
