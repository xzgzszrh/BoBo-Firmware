// The Today page on button boards (components/ButtonDevice.h): no focus, six
// zones on six keys. Two cards on the side keys (正在阅读, 事项) and four tiles
// on the front keys (应用中心, 我的, 控制中心, BoBo阅读), with a row of key marks
// under the tiles. Y1 has both side keys on its right edge, so the cards stack
// and carry their tab on the right; the E39P1 has one per edge, so the cards
// sit side by side with their tabs on the outer edges.
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "TodayHomeUi.h"
#include "components/BraunKeys.h"
#include "components/ButtonDevice.h"
#include "components/MainTabBarHelper.h"
#include "components/PlannerUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/icons/boboReadIcon.h"
#include "components/icons/controlCenterIcons.h"
#include "fontIds.h"
#include "planner/Agenda.h"
#include "util/TimeUtils.h"

namespace chrome = ui::chrome;

namespace {
constexpr int kPad = ui::px(10);       // screen margin around the cards
constexpr int kCardGap = ui::px(10);   // between the two cards
constexpr int kInner = ui::px(14);     // card padding
constexpr int kTabH = ui::px(26);      // the key tab on a card
constexpr int kTabTop = ui::px(12);
constexpr int kKeysH = ui::px(30);     // the row of key marks
constexpr int kTilesH = ui::px(176);
constexpr int kTileD = ui::px(68);     // tile disc
constexpr int kMark = ui::px(11);      // key mark half-width
constexpr int kTrackH = ui::px(10);

int lineHeight(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

// A solid triangle centred on (cx, cy): 'u' up, 'd' down, 'l' left, 'r' right.
void triangle(const GfxRenderer& r, const int cx, const int cy, const int half, const char dir, const bool black) {
  int xs[3], ys[3];
  switch (dir) {
    case 'u':
      xs[0] = cx - half, ys[0] = cy + half / 2, xs[1] = cx + half, ys[1] = cy + half / 2, xs[2] = cx, ys[2] = cy - half / 2;
      break;
    case 'd':
      xs[0] = cx - half, ys[0] = cy - half / 2, xs[1] = cx + half, ys[1] = cy - half / 2, xs[2] = cx, ys[2] = cy + half / 2;
      break;
    case 'l':
      xs[0] = cx + half / 2, ys[0] = cy - half, xs[1] = cx + half / 2, ys[1] = cy + half, xs[2] = cx - half / 2, ys[2] = cy;
      break;
    default:
      xs[0] = cx - half / 2, ys[0] = cy - half, xs[1] = cx - half / 2, ys[1] = cy + half, xs[2] = cx + half / 2, ys[2] = cy;
      break;
  }
  r.fillPolygon(xs, ys, 3, black);
}
}  // namespace

void TodayHomeUi::drawHomeCard(const Rect& r, const char* title, const char* aside, const char* keyLabel,
                               const char keyDir, const bool tabRight) {
  chrome::card(renderer, r, true, ui::px(14));
  // The key tab: a black capsule flush with the card edge that faces the key.
  const int tabW = renderer.getTextWidth(SMALL_FONT_ID, keyLabel) + ui::px(34);
  const int tabY = r.y + kTabTop;
  const int tabX = tabRight ? r.x + r.width - tabW : r.x;
  renderer.fillRoundedRect(tabX, tabY, tabW, kTabH, kTabH / 2, Color::Black);
  const int textY = tabY + (kTabH - lineHeight(renderer, SMALL_FONT_ID)) / 2;
  const int arrowX = tabRight ? tabX + tabW - ui::px(14) : tabX + ui::px(14);
  triangle(renderer, arrowX, tabY + kTabH / 2, ui::px(5), keyDir, false);
  const int labelX = tabRight ? tabX + ui::px(10) : tabX + ui::px(24);
  renderer.drawText(SMALL_FONT_ID, labelX, textY, keyLabel, false);
  // The card's name on the other side, an aside (a count) after it.
  const int titleY = tabY + (kTabH - lineHeight(renderer, UI_10_FONT_ID)) / 2;
  const int titleW = renderer.getTextWidth(UI_10_FONT_ID, title, EpdFontFamily::BOLD);
  const int asideW = aside ? renderer.getTextWidth(SMALL_FONT_ID, aside) : 0;
  const int titleX = tabRight ? r.x + kInner : r.x + r.width - kInner - titleW - (aside ? asideW + ui::px(6) : 0);
  renderer.drawText(UI_10_FONT_ID, titleX, titleY, title, true, EpdFontFamily::BOLD);
  if (aside) renderer.drawText(SMALL_FONT_ID, titleX + titleW + ui::px(6), textY, aside);
}

void TodayHomeUi::drawReadingNarrow(const Rect& inner) {
  const HomeBook& book = books_.front();
  const int smallH = lineHeight(renderer, SMALL_FONT_ID);
  const int titleH = lineHeight(renderer, UI_12_FONT_ID);
  const int pillH = ui::px(38);
  // Text and the pill take the foot of the card; the cover the rest, 2:3.
  const int textH = titleH + smallH + ui::px(10) + kTrackH + ui::px(12) + pillH + ui::px(10);
  const int coverH = std::max(0, std::min(inner.height - textH, inner.width * 3 / 2));
  const int coverW = coverH * 2 / 3;
  drawCover(book, Rect{inner.x + (inner.width - coverW) / 2, inner.y, coverW, coverH});
  int y = inner.y + coverH + ui::px(8);
  plannerui::line(renderer, UI_12_FONT_ID, inner.x, y, inner.width, book.title);
  y += titleH;
  if (!book.author.empty()) plannerui::line(renderer, SMALL_FONT_ID, inner.x, y, inner.width, book.author);
  y += smallH + ui::px(10);
  if (book.progress >= 0) {
    char percent[8];
    snprintf(percent, sizeof(percent), "%d%%", std::clamp(book.progress, 0, 100));
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, percent);
    const int trackW = std::max(kTrackH, inner.width - pw - ui::px(8));
    renderer.drawRoundedRect(inner.x, y, trackW, kTrackH, chrome::kStroke, kTrackH / 2, true);
    const int fill = std::clamp(trackW * book.progress / 100, book.progress > 0 ? kTrackH : 0, trackW);
    if (fill > 0) renderer.fillRoundedRect(inner.x, y, fill, kTrackH, kTrackH / 2, Color::Black);
    renderer.drawText(SMALL_FONT_ID, inner.x + inner.width - pw, y + (kTrackH - smallH) / 2, percent);
  }
  const Rect pill{inner.x, inner.y + inner.height - pillH, inner.width, pillH};
  chrome::pill(renderer, pill, UI_10_FONT_ID, tr(STR_RESUME), true);
}

void TodayHomeUi::drawHomeTiles(const int top, const int bottom) {
  const int w = renderer.getScreenWidth();
  const int cw = w / 4;
  struct Tile {
    const uint8_t* gray;
    const freeink::Icon* icon;
    const char* label;
    const char* sub;
  };
  const Tile tiles[4] = {
      {TabAppsLineIcon, nullptr, tr(STR_BH_APPS), tr(STR_BH_APPS_SUB)},
      {TabMeLineIcon, nullptr, tr(STR_TAB_ME), tr(STR_BH_ME_SUB)},
      {nullptr, &icon_cc_h_settings, tr(STR_CC_TITLE), tr(STR_BH_CC_SUB)},
      {nullptr, &icon_app_boboread, tr(STR_BOBOREAD_APP), tr(STR_BH_READ_SUB)},
  };
  const int keysTop = bottom - kKeysH;
  const int labelH = lineHeight(renderer, UI_10_FONT_ID);
  for (int i = 0; i < 4; ++i) {
    const int cx = i * cw + cw / 2;
    const int cy = top + ui::px(16) + kTileD / 2;
    ui::keys::Face face;
    face.icon = tiles[i].icon;
    ui::keys::roundKey(renderer, cx, cy, kTileD, face, false);
    if (tiles[i].gray) {
      const int s = MainTabBarHelper::ICON_SIZE;
      renderer.drawIconGray(tiles[i].gray, cx - s / 2, cy - s / 2, s);
    }
    int y = cy + kTileD / 2 + ui::px(10);
    const int lw = renderer.getTextWidth(UI_10_FONT_ID, tiles[i].label, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, cx - lw / 2, y, tiles[i].label, true, EpdFontFamily::BOLD);
    y += labelH + ui::px(2);
    ui::keys::label(renderer, cx, y, cw - ui::px(8), tiles[i].sub);
    if (i > 0) renderer.fillRect(i * cw, top + ui::px(20), 1, keysTop - top - ui::px(40), true);
    triangle(renderer, cx, keysTop + kKeysH / 2, kMark, 'd', true);
  }
  renderer.fillRect(0, keysTop, w, chrome::kHairline * 2, true);
}

void TodayHomeUi::drawButtonHome(const bool sleeping) {
  targets_.clear();
  stops_.clear();
  shown_.clear();
  pending_ = {};
  hasGrid_ = hasTimer_ = false;
  pomoRectCount_ = 0;
  pomo_ = pomodoro::snapshot();
  awakeDraw_ = !sleeping;
  const int w = renderer.getScreenWidth();
  const auto& m = UITheme::getInstance().getMetrics();
  renderer.clearScreen();
  if (sleeping) {
    const char* note = tr(STR_TODAY_SLEEPING);
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, note);
    renderer.drawText(SMALL_FONT_ID, (w - tw) / 2,
                      chrome::textTop(renderer, SMALL_FONT_ID, m.topPadding, m.batteryBarHeight), note);
  } else {
    GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.batteryBarHeight}, nullptr);
  }
  int viewTop = 0, viewRight = 0, viewBottom = 0, viewLeft = 0;
  renderer.getOrientedViewableTRBL(&viewTop, &viewRight, &viewBottom, &viewLeft);
  const int bottom = renderer.getScreenHeight() - viewBottom;
  const int tilesTop = bottom - kKeysH - kTilesH;
  const int top = m.topPadding + m.batteryBarHeight + ui::px(6);
  const int cardsBottom = tilesTop - ui::px(4);

  char count[32] = "";
  if (today_.valid) {
    const auto all = planner::todayAgenda(today_, shown_, 99);
    snprintf(count, sizeof(count), tr(STR_BH_TODAY_FMT), static_cast<int>(all.size()));
  }

  Rect read, tasks;
  const bool stacked = buttonui::kSideKeys == buttonui::SideKeys::RightPair;
  if (stacked) {
    const int ch = (cardsBottom - top - kCardGap) / 2;
    read = Rect{kPad, top, w - kPad * 2, ch};
    tasks = Rect{kPad, top + ch + kCardGap, w - kPad * 2, cardsBottom - top - ch - kCardGap};
    drawHomeCard(read, tr(STR_BH_READING), nullptr, tr(STR_BH_KEY_UP), 'u', true);
    drawHomeCard(tasks, tr(STR_TAB_TASKS), count[0] ? count : nullptr, tr(STR_BH_KEY_DOWN), 'd', true);
  } else {
    const int cw = (w - kPad * 2 - kCardGap) / 2;
    read = Rect{kPad, top, cw, cardsBottom - top};
    tasks = Rect{kPad + cw + kCardGap, top, w - kPad * 2 - kCardGap - cw, cardsBottom - top};
    drawHomeCard(read, tr(STR_BH_READING), nullptr, tr(STR_BH_KEY_LEFT), 'l', false);
    drawHomeCard(tasks, tr(STR_TAB_TASKS), count[0] ? count : nullptr, tr(STR_BH_KEY_RIGHT), 'r', true);
  }

  // Card contents reuse the page's own blocks inside each card's inner box.
  const int contentTop = kTabTop + kTabH + ui::px(14);
  const Rect readInner{read.x + kInner, read.y + contentTop, read.width - kInner * 2,
                       read.height - contentTop - kInner};
  side_ = readInner.x;
  right_ = readInner.x + readInner.width;
  slotBottom_ = readInner.y + readInner.height;
  if (books_.empty())
    drawNoBook(readInner.y);
  else if (stacked)
    drawReading(readInner.y, 0);
  else
    drawReadingNarrow(readInner);

  side_ = tasks.x + kInner;
  right_ = tasks.x + tasks.width - kInner;
  footerRule_ = tasks.y + tasks.height - kInner / 2;
  drawRows(tasks.y + contentTop - ui::px(6));

  drawHomeTiles(tilesTop, bottom);
  drawnMinute_ = TimeUtils::getCurrentValidTimestamp() / 60;
  awakeDraw_ = !sleeping;
}
