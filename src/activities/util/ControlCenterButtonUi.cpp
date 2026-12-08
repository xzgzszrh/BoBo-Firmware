#include "ControlCenterButtonUi.h"

#if BOBO_BUTTON_UI

#include <GfxRenderer.h>

#include <algorithm>
#include <string>
#include <vector>

#include "activities/MainTab.h"
#include "components/BraunKeys.h"
#include "components/UITheme.h"
#include "components/icons/controlCenterIcons.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"

namespace ui::cc {

namespace {

// Mockup e4-control-device (552 px wide; the Y1 is 568), in S3 units.
constexpr int kSide = px(24);          // left and right margin
constexpr int kOutline = px(2);        // tile and row outline
constexpr int kFocusOutline = px(4);   // a focused row's outline; the ring around a focused tile
constexpr int kFocusGap = px(3);       // paper between a focused tile and its ring
constexpr int kCorner = px(14);
constexpr int kTitleTop = px(6);       // below the status strip
constexpr int kTitleToTiles = px(14);
constexpr int kTileH = px(72);
constexpr int kTileMinPad = px(4);     // a squeezed tile keeps this much above and below its two lines
constexpr int kGutter = px(12);        // between tiles, and between rows
constexpr int kTilePad = px(16);
constexpr int kTileIcon = px(30);      // the slot a tile's glyph is centred in
constexpr int kIconToText = px(12);
constexpr int kSectionTop = px(16);
constexpr int kSectionToRows = px(6);
constexpr int kRowPadX = px(16);
constexpr int kRowPadY = px(12);
constexpr int kRowIcon = px(24);
constexpr int kRowIconToText = px(10);
constexpr int kLabelToValue = px(12);
constexpr int kHintTop = px(6);        // the adjust hint under the row's line
constexpr int kPillPadX = px(10);
constexpr int kPillPadY = px(2);
constexpr int kArrowW = px(6);
constexpr int kArrowH = px(10);
constexpr int kArrowGap = px(8);
constexpr int kNoteTop = px(14);
constexpr int kBottomGap = px(6);      // above the guide bar
constexpr int kNoteLines = 2;

void fillRounded(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int radius,
                 const bool black) {
  if (w <= 0 || h <= 0) return;
  r.fillRoundedRect(x, y, w, h, std::min(radius, std::min(w, h) / 2), black ? Color::Black : Color::White);
}

// Outline of width t: the shape in black, its inside (inset t) in white.
void outlined(const GfxRenderer& r, const Rect& rect, const int radius, const int t) {
  fillRounded(r, rect.x, rect.y, rect.width, rect.height, radius, true);
  fillRounded(r, rect.x + t, rect.y + t, rect.width - 2 * t, rect.height - 2 * t, std::max(1, radius - t), false);
}

void text(const GfxRenderer& r, const int font, const int x, const int y, const char* s, const int maxWidth,
          const bool black) {
  if (!s || !*s || maxWidth <= 0) return;
  const std::string fitted = r.truncatedText(font, s, maxWidth);
  r.drawText(font, x, y, fitted.c_str(), black);
}

// Icon centred in a slot.
void iconIn(const GfxRenderer& r, const freeink::Icon& icon, const int sx, const int sy, const int sw, const int sh,
            const bool black) {
  ui::keys::drawBits(r, icon.bits, icon.w, icon.h, sx + (sw - icon.w) / 2, sy + (sh - icon.h) / 2, black);
}

const freeink::Icon& tileIcon(const Entry& e) {
  switch (e.item) {
    case Item::Wifi:
      return e.glyph == TileGlyph::WifiOff ? icon_cc_w_wifi_off : icon_cc_w_wifi;
    case Item::Saver:
      return icon_cc_r_saver;
    case Item::Night:
      return icon_cc_r_night;
    case Item::Rotate:
      return icon_cc_r_rotate;
    default:
      return icon_cc_q_refresh;
  }
}

const freeink::Icon& rowIcon(const Item item) {
  switch (item) {
    case Item::FullRefresh:
      return icon_refresh_cw_24;
    case Item::AutoSleep:
      return icon_moon_24;
    default:
      return icon_image_24;
  }
}

void drawTile(const GfxRenderer& r, const Page& p, const Entry& e, const Rect& rect, const bool focused) {
  if (focused) {
    // A ring outside the tile, so the focus reads the same on a black (on) and a white (off) tile.
    const int o = kFocusGap + kFocusOutline;
    fillRounded(r, rect.x - o, rect.y - o, rect.width + 2 * o, rect.height + 2 * o, kCorner + o, true);
    fillRounded(r, rect.x - kFocusGap, rect.y - kFocusGap, rect.width + 2 * kFocusGap, rect.height + 2 * kFocusGap,
                kCorner + kFocusGap, false);
  }
  if (e.on)
    fillRounded(r, rect.x, rect.y, rect.width, rect.height, kCorner, true);
  else
    outlined(r, rect, kCorner, kOutline);
  const bool ink = !e.on;
  const int sx = rect.x + kTilePad, sy = rect.y + (rect.height - kTileIcon) / 2;
  if (e.item == Item::Wifi && e.glyph == TileGlyph::Cellular) {
    if (p.cellGlyph) p.cellGlyph(r, sx + (kTileIcon - p.cellGlyphW) / 2, sy + (kTileIcon - p.cellGlyphH) / 2, 1, ink);
  } else {
    iconIn(r, tileIcon(e), sx, sy, kTileIcon, kTileIcon, ink);
  }
  const int tx = sx + kTileIcon + kIconToText;
  const int tw = rect.x + rect.width - kTilePad - tx;
  const int bodyH = r.getLineHeight(UI_10_FONT_ID), smallH = r.getLineHeight(SMALL_FONT_ID);
  const int top = rect.y + (rect.height - bodyH - smallH) / 2;
  text(r, UI_10_FONT_ID, tx, top, e.label, tw, ink);
  text(r, SMALL_FONT_ID, tx, top + bodyH, e.value, tw, ink);
}

void drawRow(const GfxRenderer& r, const Page& p, const Entry& e, const Rect& rect, const bool focused,
             const bool adjusting) {
  outlined(r, rect, kCorner, focused ? kFocusOutline : kOutline);
  const int bodyH = r.getLineHeight(UI_10_FONT_ID);
  const int lineH = std::max(bodyH, kRowIcon);
  const int ly = rect.y + kRowPadY;
  const int textY = ly + (lineH - bodyH) / 2;
  iconIn(r, rowIcon(e.item), rect.x + kRowPadX, ly, kRowIcon, lineH, true);
  const int labelX = rect.x + kRowPadX + kRowIcon + kRowIconToText;
  const int right = rect.x + rect.width - kRowPadX;
  const int valueMax = (right - labelX) / 2;

  int valueLeft = right;
  if (adjusting) {
    // The value in a black pill between two arrows: 减少 / 增加 step it.
    const int arrows = 2 * (kArrowW + kArrowGap);
    const int tw = std::max(0, std::min(r.getTextWidth(UI_10_FONT_ID, e.value), valueMax - arrows - 2 * kPillPadX));
    const int pillW = tw + arrows + 2 * kPillPadX, pillH = bodyH + 2 * kPillPadY;
    const int pillX = right - pillW, pillY = ly + (lineH - pillH) / 2;
    fillRounded(r, pillX, pillY, pillW, pillH, pillH / 2, true);
    const int cy = pillY + pillH / 2;
    const int lx = pillX + kPillPadX, rx = pillX + pillW - kPillPadX;
    int ys[3] = {cy, cy - kArrowH / 2, cy + kArrowH / 2};
    int left[3] = {lx, lx + kArrowW, lx + kArrowW};
    int rightArrow[3] = {rx, rx - kArrowW, rx - kArrowW};
    r.fillPolygon(left, ys, 3, false);
    r.fillPolygon(rightArrow, ys, 3, false);
    text(r, UI_10_FONT_ID, lx + kArrowW + kArrowGap, textY, e.value, tw, false);
    valueLeft = pillX;
  } else if (e.value && *e.value) {
    const int tw = std::min(r.getTextWidth(UI_10_FONT_ID, e.value), valueMax);
    text(r, UI_10_FONT_ID, right - tw, textY, e.value, tw, true);
    valueLeft = right - tw;
  }
  text(r, UI_10_FONT_ID, labelX, textY, e.label, valueLeft - kLabelToValue - labelX, true);
  if (adjusting) {
    text(r, SMALL_FONT_ID, rect.x + kRowPadX, ly + lineH + kHintTop, p.adjustHint, rect.width - 2 * kRowPadX, true);
  }
}

}  // namespace

void drawPage(const GfxRenderer& r, const Page& p, const int bottom) {
  const int w = r.getScreenWidth();
  const int titleH = r.getLineHeight(UI_12_FONT_ID);
  const int bodyH = r.getLineHeight(UI_10_FONT_ID);
  const int smallH = r.getLineHeight(SMALL_FONT_ID);
  const int contentW = w - 2 * kSide;

  r.fillRect(0, 0, w, bottom, false);
  const int stripTop = UITheme::getInstance().getMetrics().topPadding;
  GUI.drawHeader(r, Rect{0, stripTop, w, MainTabs::statusBarHeight}, nullptr, nullptr, false);

  // Title, and the small "Back closes" at its right on the same baseline band.
  const int titleY = stripTop + MainTabs::statusBarHeight + kTitleTop;
  const int hintW = p.titleHint && *p.titleHint ? std::min(r.getTextWidth(SMALL_FONT_ID, p.titleHint), contentW / 2) : 0;
  text(r, UI_12_FONT_ID, kSide, titleY, p.title, contentW - (hintW ? hintW + kGutter : 0), true);
  if (hintW) text(r, SMALL_FONT_ID, w - kSide - hintW, titleY + titleH - smallH, p.titleHint, hintW, true);

  const int count = std::min<int>(p.count, kPageItemCount);
  int tiles = 0, rows = 0;
  for (int i = 0; i < count; ++i) isRow(p.entries[i].item) ? ++rows : ++tiles;
  // An odd number of tiles: the first (Wi-Fi) takes the whole width, the rest go two by two.
  const bool wideFirst = tiles % 2 == 1;
  const int tileRows = wideFirst ? 1 + (tiles - 1) / 2 : tiles / 2;
  const int lineH = std::max(bodyH, kRowIcon);
  const int rowH = lineH + 2 * kRowPadY;
  const int hintH = kHintTop + smallH;
  const bool section = rows > 0 && p.section && *p.section;

  // Vertical budget: the note goes first when the page does not fit, then the tiles get shorter.
  const int tilesTop = titleY + titleH + kTitleToTiles;
  const int limit = bottom - kBottomGap;
  const int rowsH = rows ? rows * rowH + (rows - 1) * kGutter + (p.adjusting ? hintH : 0) : 0;
  const int fixed = tilesTop + std::max(0, tileRows - 1) * kGutter + kSectionTop +
                    (section ? smallH + kSectionToRows : 0) + rowsH;
  std::vector<std::string> noteLines;
  if (p.note && *p.note) noteLines = r.wrappedText(SMALL_FONT_ID, p.note, contentW, kNoteLines);
  int tileH = kTileH;
  const int noteH = noteLines.empty() ? 0 : kNoteTop + static_cast<int>(noteLines.size()) * smallH;
  if (fixed + tileRows * tileH + noteH > limit) noteLines.clear();
  if (tileRows > 0 && fixed + tileRows * tileH > limit) {
    tileH = std::max(bodyH + smallH + 2 * kTileMinPad, (limit - fixed) / tileRows);
  }

  // Tiles.
  Rect rects[kPageItemCount];
  const int half = (contentW - kGutter) / 2;
  int y = tilesTop, tilesEnd = tilesTop - kSectionTop, t = 0;
  for (int i = 0; i < count; ++i) {
    if (isRow(p.entries[i].item)) continue;
    if (wideFirst && t == 0) {
      rects[i] = Rect{kSide, y, contentW, tileH};
      y += tileH + kGutter;
    } else {
      const int col = (wideFirst ? t - 1 : t) % 2;
      rects[i] = Rect{col ? w - kSide - half : kSide, y, half, tileH};
      if (col == 1 || t == tiles - 1) y += tileH + kGutter;
    }
    tilesEnd = rects[i].y + rects[i].height;
    ++t;
  }

  // Section label and rows.
  y = tilesEnd + kSectionTop;
  if (section) {
    text(r, SMALL_FONT_ID, kSide, y, p.section, contentW, true);
    y += smallH + kSectionToRows;
  }
  int rowsEnd = y;
  for (int i = 0; i < count; ++i) {
    if (!isRow(p.entries[i].item)) continue;
    const int h = rowH + (p.adjusting && i == p.focus ? hintH : 0);
    rects[i] = Rect{kSide, y, contentW, h};
    rowsEnd = y + h;
    y += h + kGutter;
  }

  for (int i = 0; i < count; ++i) {
    const Entry& e = p.entries[i];
    const bool focused = i == p.focus;
    if (isRow(e.item))
      drawRow(r, p, e, rects[i], focused, focused && p.adjusting);
    else
      drawTile(r, p, e, rects[i], focused);
  }

  int noteY = rowsEnd + kNoteTop;
  for (const std::string& line : noteLines) {
    r.drawText(SMALL_FONT_ID, kSide, noteY, line.c_str(), true);
    noteY += smallH;
  }
}

}  // namespace ui::cc

#endif  // BOBO_BUTTON_UI
