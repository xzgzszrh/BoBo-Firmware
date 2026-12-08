#include "BoBoHomeUi.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "BoBoReadUi.h"
#include "components/UiChrome.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"

namespace boboread {
namespace {
using Page = BoBoHomeUi::Page;
using Book = BoBoHomeUi::Book;
using home::Hits;
using home::Target;
using flat::Box;
namespace kit = layout::kit;
namespace chrome = ui::chrome;

// UI.md 5.1 in S3 units (Plus = x 1.4); the covers a little larger than the
// mockup's (big covers, little empty space).
constexpr int kHeroCoverW = ui::px(80), kHeroCoverH = ui::px(120);
constexpr int kRecentCoverW = ui::px(64), kRecentCoverH = ui::px(96);
constexpr int kCoverTextGap = ui::px(14);
constexpr int kHeroCardH = kHeroCoverH + 2 * kit::kCardPad;
constexpr int kRecentCardH = kRecentCoverH + 2 * kit::kCardPad;
constexpr int kLineGap = ui::pick(3, 4);
constexpr int kDescGap = ui::px(4);
constexpr int kGaugeGap = ui::px(12);
constexpr int kPillInset = ui::px(24);
constexpr int kPillH = ui::px(64);
constexpr int kDotD = ui::px(40);
constexpr int kWeekH = ui::px(44);
constexpr int kYearGap = ui::px(16);
constexpr int kYearHeadGap = ui::px(14);
constexpr int kSpine = ui::pick(4, 5);
constexpr int kPad = ui::pick(8, 10);
constexpr int kFocusPad = ui::pick(4, 5);

struct Metrics {
  int W = 0, contentW = 0, headH = 0, bodyH = 0, smallH = 0;
  explicit Metrics(const GfxRenderer& r)
      : W(r.getScreenWidth()),
        contentW(r.getScreenWidth() - 2 * kit::kMargin),
        headH(r.getLineHeight(UI_12_FONT_ID)),
        bodyH(r.getLineHeight(UI_10_FONT_ID)),
        smallH(r.getLineHeight(SMALL_FONT_ID)) {}
};

std::string str(const char* s) { return s ? s : ""; }

void heavy(const GfxRenderer& r, const int font, const int x, const int y, const std::string& s) {
  flat::drawText(r, font, x, y, s);
  flat::drawText(r, font, x + 1, y, s);
}

int centred(const GfxRenderer& r, const int font, const int y, const std::string& s, const int width,
            const bool bold = false) {
  const std::string t = flat::truncate(r, font, s, width);
  const int w = flat::textWidth(r, font, t);
  const int x = (r.getScreenWidth() - w) / 2;
  if (bold)
    heavy(r, font, x, y, t);
  else
    flat::drawText(r, font, x, y, t);
  return w;
}

// A centred line with a chevron after it; returns the box it takes.
Box centredChevron(const GfxRenderer& r, const int font, const int y, const std::string& s, const int width,
                   const bool bold) {
  const int half = ui::px(5);
  const int extra = ui::px(8) + half;
  const std::string t = flat::truncate(r, font, s, width - extra);
  const int w = flat::textWidth(r, font, t) + extra;
  const int x = (r.getScreenWidth() - w) / 2;
  if (bold)
    heavy(r, font, x, y, t);
  else
    flat::drawText(r, font, x, y, t);
  drawChevron(r, x + w - half / 2, y + r.getLineHeight(font) / 2, half, Chevron::Right, true, ui::pick(2, 2));
  return Box{x - ui::px(8), y - ui::px(6), w + ui::px(16), r.getLineHeight(font) + ui::px(12)};
}

void cover(const GfxRenderer& r, const Page& p, const Box& c, const int slot, const Book& book) {
  flat::shadow(r, c);
  if (p.paintCover && p.paintCover(p.user, c, slot)) return;
  flat::placeholder(r, c, str(book.title), "", kSpine, kPad, SMALL_FONT_ID, 3);
}

bool focused(const Page& p, const Target t, const int index = 0) { return p.focus == t && p.focusIndex == index; }

void focusRing(const GfxRenderer& r, const Box& b) {
  r.drawRoundedRect(b.x - kFocusPad, b.y - kFocusPad, b.w + 2 * kFocusPad, b.h + 2 * kFocusPad, ui::pick(2, 3),
                    ui::px(10), true);
}

// The "…" slot at a card's right; Solid when the button cursor is on it.
Box moreSlot(const GfxRenderer& r, const Box& card, const bool focus) {
  const Box slot{card.right() - kit::kSlot, card.cy() - kit::kSlot / 2, kit::kSlot, kit::kSlot};
  if (focus) chrome::fillCircle(r, slot.cx() - kit::kDisc / 2, slot.cy() - kit::kDisc / 2, kit::kDisc, true);
  flat::moreDots(r, slot.cx(), slot.cy(), !focus);
  return slot;
}

// A book card: cover at the left, title (<= 2 lines), author, chapter, the
// status at the cover's foot; "…" at the right. Returns the "…" slot.
Box bookCard(const GfxRenderer& r, const Page& p, const Metrics& m, const Box& card, const int coverW,
             const int coverH, const int slot, const Book& book, const char* chapter, const bool focus,
             const bool moreFocus, const int clipRight) {
  flat::card(r, card, focus);
  const Box c{card.x + kit::kCardPad, card.y + kit::kCardPad, coverW, coverH};
  cover(r, p, c, slot, book);
  const int tx = c.right() + kCoverTextGap;
  const int right = std::min(card.right() - kit::kSlot, clipRight);
  const int tw = std::max(0, right - tx);
  int y = c.y;
  for (const auto& line : flat::wrap(r, UI_10_FONT_ID, str(book.title), tw, 2)) {
    heavy(r, UI_10_FONT_ID, tx, y, line);
    y += m.bodyH;
  }
  y += kLineGap;
  const int statusY = c.bottom() - m.smallH;
  if (book.author && *book.author && y + m.smallH <= statusY) {
    flat::drawText(r, SMALL_FONT_ID, tx, y, flat::truncate(r, SMALL_FONT_ID, book.author, tw));
    y += m.smallH + kLineGap;
  }
  if (chapter && *chapter && y + m.smallH <= statusY)
    flat::drawText(r, SMALL_FONT_ID, tx, y, flat::truncate(r, SMALL_FONT_ID, chapter, tw));
  if (book.status && *book.status)
    flat::drawText(r, SMALL_FONT_ID, tx, statusY, flat::truncate(r, SMALL_FONT_ID, book.status, tw));
  if (card.right() > clipRight) return Box{};
  return moreSlot(r, card, moreFocus);
}

// --- blocks -----------------------------------------------------------------------
enum Block { kContinue, kRecent, kGoal, kPill, kWeek, kStreak, kYear, kSummary, kBlocks };

int descLines(const GfxRenderer& r, const Page& p, const Metrics& m) {
  return static_cast<int>(flat::wrap(r, SMALL_FONT_ID, str(p.goalDesc), m.contentW, 2).size());
}

int yearSlotW(const Metrics& m) { return (m.contentW - 2 * kYearGap) / 3; }

void plan(const GfxRenderer& r, const Page& p, const Metrics& m, const int band, layout::FlowBlock* b) {
  const int gaugeTop = m.headH + kDescGap + descLines(r, p, m) * m.smallH + kGaugeGap;
  const int half = kit::kRingStrokeGauge / 2;
  const int maxR = std::min(kit::kGaugeMaxR, m.contentW / 2);
  const int minR = std::min(kit::kGaugeMinR, maxR);
  b[kContinue] = {m.headH + kit::kHeadGap + kHeroCardH + kit::kShadow, 0};
  b[kRecent] = {p.recentCount > 0 ? m.headH + kit::kHeadGap + kRecentCardH + kit::kShadow : 0, 0};
  b[kGoal] = {gaugeTop + minR + half + 2, gaugeTop + maxR + half + 2};
  b[kPill] = {kPillH, 0};
  b[kWeek] = {p.showWeek ? kWeekH : 0, 0};
  b[kStreak] = {p.showWeek && p.streak1 ? m.bodyH + (p.streak2 ? kLineGap + m.smallH : 0) : 0, 0};
  const int slotH = yearSlotW(m) * 3 / 2;
  b[kYear] = {kit::kCardStroke + kYearHeadGap + m.headH + kit::kHeadGap + slotH + kit::kShadow + kit::kHeadGap +
                  m.smallH,
              0};
  b[kSummary] = {p.showWeek && p.weekLine ? 2 * m.smallH + kLineGap : 0, 0};
  (void)band;
}

void drawTitleRow(const GfxRenderer& r, const Page& p, Hits& hits) {
  const auto row = layout::titleRow(r.getScreenWidth(), flat::kStripBottom);
  flat::largeTitle(r, p.titleFont, row, str(p.title), "", row.buttonsLeft(2));
  // The mini goal ring (C7): today's share of the goal, the minutes in it.
  const Box ringSlot = row.slot[1];
  const int d = kit::kDisc;
  const int stroke = ui::pick(3, 4);
  gauge::Ring ring;
  ring.cx = ringSlot.x + ringSlot.w / 2.0f;
  ring.cy = ringSlot.y + ringSlot.h / 2.0f;
  ring.rMid = d / 2.0f - stroke / 2.0f;
  ring.half = stroke / 2.0f;
  ring.full = true;
  ring.permille = p.todayPermille;
  flat::ring(r, ring);
  const std::string minutes = p.todayMinutes ? p.todayMinutes : "-";
  const int mw = flat::textWidth(r, SMALL_FONT_ID, minutes);
  heavy(r, SMALL_FONT_ID, ringSlot.cx() - mw / 2, ringSlot.cy() - r.getLineHeight(SMALL_FONT_ID) / 2, minutes);
  if (focused(p, Target::GoalRing)) chrome::strokeCircle(r, ringSlot.x, ringSlot.y, ringSlot.w, ui::pick(2, 3), true);
  hits.add(Target::GoalRing, 0, ringSlot);
  flat::roundButton(r, row.slot[0], focused(p, Target::Settings) ? flat::Round::Solid : flat::Round::Ring,
                    &icon_settings_30);
  hits.add(Target::Settings, 0, row.slot[0]);
}

void drawContinue(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, Hits& hits) {
  heavy(r, UI_12_FONT_ID, kit::kMargin, y, str(p.continueHeading));
  const Box card{kit::kMargin, y + m.headH + kit::kHeadGap, m.contentW, kHeroCardH};
  if (p.hero.title) {
    hits.add(Target::Hero, 0, card);
    const Box more = bookCard(r, p, m, card, kHeroCoverW, kHeroCoverH, home::kHeroSlot, p.hero, p.chapter,
                              focused(p, Target::Hero), focused(p, Target::HeroMore), m.W);
    hits.add(Target::HeroMore, 0, more);
    return;
  }
  flat::card(r, card);
  const int bw = std::min(m.contentW - 2 * kit::kCardPad, ui::px(200));
  const int total = m.bodyH + ui::px(12) + kit::kSlot;
  int ty = card.y + (card.h - total) / 2;
  centred(r, UI_10_FONT_ID, ty, str(p.noCurrent), m.contentW - 2 * kit::kCardPad);
  const Box button{(m.W - bw) / 2, ty + m.bodyH + ui::px(12), bw, kit::kSlot};
  flat::flatButton(r, button, UI_10_FONT_ID, str(p.openShelf));
  if (focused(p, Target::Shelf)) focusRing(r, button);
  hits.add(Target::Shelf, 0, button);
}

void drawRecent(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, Hits& hits) {
  const int w = flat::headingChevron(r, UI_12_FONT_ID, kit::kMargin, y, str(p.recentHeading));
  const Box heading{kit::kMargin - ui::px(6), y - ui::px(8), w + ui::px(16), m.headH + ui::px(16)};
  if (focused(p, Target::RecentHeading)) focusRing(r, heading);
  hits.add(Target::RecentHeading, 0, heading);
  const auto c = layout::carousel(m.W);
  const int first = std::clamp(p.carousel, 0, std::max(0, p.recentCount - 1));
  const int cy = y + m.headH + kit::kHeadGap;
  // The card cut by the right edge is clipped to the screen (text runs off it, as on a phone).
  const auto clip = r.getClipRect();
  r.setClipRect(0, 0, m.W, r.getScreenHeight());
  for (int i = first; i < p.recentCount && c.visible(i, first); ++i) {
    const Box card{c.x(i, first), cy, c.cardW, kRecentCardH};
    const bool whole = card.right() <= m.W;
    const Box more = bookCard(r, p, m, card, kRecentCoverW, kRecentCoverH, home::kRecentSlot + i, p.recent[i],
                              nullptr, whole && focused(p, Target::Recent, i), focused(p, Target::RecentMore, i), m.W);
    if (whole) {
      hits.add(Target::Recent, i, card);
      hits.add(Target::RecentMore, i, more);
    } else {
      const Box peek{card.x, card.y, m.W - card.x, card.h};
      if (focused(p, Target::RecentNext, i)) focusRing(r, Box{peek.x, peek.y, peek.w - kFocusPad - 2, peek.h});
      hits.add(Target::RecentNext, i, peek);
    }
  }
  r.setClipRect(clip[0], clip[1], clip[2], clip[3]);
}

void drawGoal(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, const int h, Hits& hits) {
  centred(r, UI_12_FONT_ID, y, str(p.goalHeading), m.contentW, true);
  int ty = y + m.headH + kDescGap;
  for (const auto& line : flat::wrap(r, SMALL_FONT_ID, str(p.goalDesc), m.contentW, 2)) {
    centred(r, SMALL_FONT_ID, ty, line, m.contentW);
    ty += m.smallH;
  }
  const int ringTop = ty + kGaugeGap;
  const int half = kit::kRingStrokeGauge / 2;
  const int rOut = std::max(ui::px(40), std::min(std::min(kit::kGaugeMaxR, m.contentW / 2), y + h - ringTop - half - 2));
  gauge::Ring ring;
  ring.cx = m.W / 2.0f;
  ring.cy = static_cast<float>(ringTop + rOut);
  ring.rMid = rOut - kit::kRingStrokeGauge / 2.0f;
  ring.half = kit::kRingStrokeGauge / 2.0f;
  ring.permille = p.goalState == BoBoHomeUi::GoalState::Counting ? p.goalPermille : 0;
  flat::ring(r, ring);
  const int cy = ringTop + rOut;
  const int inner = 2 * (rOut - kit::kRingStrokeGauge) - ui::px(24);  // what fits inside at mid height
  const int dateH = r.getLineHeight(DIGITS_DATE_FONT_ID);
  if (p.goalState == BoBoHomeUi::GoalState::SignedOut) {
    const auto lines = flat::wrap(r, SMALL_FONT_ID, str(p.signedOut), inner, 2);
    const int bw = std::min(inner, ui::px(140));
    const int bh = ui::px(40);
    int sy = cy - ui::px(6) - bh - ui::px(10) - static_cast<int>(lines.size()) * m.smallH;
    for (const auto& line : lines) {
      centred(r, SMALL_FONT_ID, sy, line, inner);
      sy += m.smallH;
    }
    const Box button{(m.W - bw) / 2, sy + ui::px(10), bw, bh};
    flat::flatButton(r, button, UI_10_FONT_ID, str(p.signIn));
    if (focused(p, Target::SignIn)) focusRing(r, button);
    hits.add(Target::SignIn, 0, button);
    return;
  }
  const bool clock = p.goalState == BoBoHomeUi::GoalState::Counting;
  const auto hint = clock ? std::vector<std::string>{} : flat::wrap(r, SMALL_FONT_ID, str(p.noClock), inner, 2);
  const int stack = m.bodyH + (clock ? dateH : static_cast<int>(hint.size()) * m.smallH + kLineGap) + m.smallH;
  int sy = cy - ui::px(4) - stack;
  centred(r, UI_10_FONT_ID, sy, str(p.goalToday), inner, true);
  sy += m.bodyH;
  if (clock) {
    centred(r, DIGITS_DATE_FONT_ID, sy, str(p.goalClock), inner);
    sy += dateH;
  } else {
    for (const auto& line : hint) {
      centred(r, SMALL_FONT_ID, sy, line, inner);
      sy += m.smallH;
    }
    sy += kLineGap;
  }
  const Box line = centredChevron(r, SMALL_FONT_ID, sy, str(p.goalLine), inner, false);
  if (focused(p, Target::Goal)) focusRing(r, line);
  hits.add(Target::Goal, 0, line);
}

void drawPill(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, Hits& hits) {
  const Box b{kit::kMargin + kPillInset, y, m.contentW - 2 * kPillInset, kPillH};
  flat::pill(r, b, str(p.pill1), str(p.pill2), focused(p, Target::Pill));
  hits.add(Target::Pill, 0, b);
}

void drawWeek(const GfxRenderer& r, const Page& p, const Metrics& m, const int y) {
  for (int i = 0; i < 7; ++i)
    flat::weekDot(r, layout::weekSlot(m.W, y, kWeekH, i), kDotD, str(p.weekLabels[i]), p.week[i]);
}

void drawStreak(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, Hits& hits) {
  Box b = centredChevron(r, UI_10_FONT_ID, y, str(p.streak1), m.contentW, true);
  if (p.streak2) {
    centred(r, SMALL_FONT_ID, y + m.bodyH + kLineGap, str(p.streak2), m.contentW);
    b.h += kLineGap + m.smallH;
  }
  if (focused(p, Target::Streak)) focusRing(r, b);
  hits.add(Target::Streak, 0, b);
}

void drawYear(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, Hits& hits) {
  r.fillRect(kit::kMargin, y, m.contentW, kit::kCardStroke, true);
  const int hy = y + kit::kCardStroke + kYearHeadGap;
  centred(r, UI_12_FONT_ID, hy, str(p.yearHeading), m.contentW, true);
  const int sw = yearSlotW(m), sh = sw * 3 / 2;
  const int sy = hy + m.headH + kit::kHeadGap;
  for (int i = 0; i < home::kYearSlots; ++i) {
    const Box slot{kit::kMargin + i * (sw + kYearGap), sy, sw, sh};
    if (i < p.yearCount) {
      cover(r, p, slot, home::kYearSlot + i, p.year[i]);
      if (focused(p, Target::Year, i)) focusRing(r, slot);
      hits.add(Target::Year, i, slot);
    } else {
      flat::emptySlot(r, slot, DIGITS_STAT_FONT_ID, i + 1);
    }
  }
  const Box line = centredChevron(r, SMALL_FONT_ID, sy + sh + kit::kShadow + kit::kHeadGap, str(p.yearLine),
                                  m.contentW, false);
  if (focused(p, Target::YearGoal)) focusRing(r, line);
  hits.add(Target::YearGoal, 0, line);
}

void drawSummary(const GfxRenderer& r, const Page& p, const Metrics& m, const int y, Hits& hits) {
  centred(r, SMALL_FONT_ID, y, str(p.weekLine), m.contentW);
  Box b = centredChevron(r, SMALL_FONT_ID, y + m.smallH + kLineGap, str(p.statsLine), m.contentW, true);
  b.y -= m.smallH + kLineGap;
  b.h += m.smallH + kLineGap;
  if (focused(p, Target::Week)) focusRing(r, b);
  hits.add(Target::Week, 0, b);
}

// An empty library: what it is and the ways in that exist on this device.
void drawEmpty(const GfxRenderer& r, const Page& p, const Metrics& m, const int top, const int bottom, Hits& hits) {
  const auto hint = flat::wrap(r, SMALL_FONT_ID, str(p.emptyHint), m.contentW, 2);
  const int gap = ui::px(12);
  const int n = std::min(p.emptyCount, 3);
  const int h = m.headH + gap + static_cast<int>(hint.size()) * m.smallH + gap + n * (kit::kSlot + gap);
  int y = top + std::max(0, (bottom - top - h) / 2);
  centred(r, UI_12_FONT_ID, y, str(p.emptyTitle), m.contentW, true);
  y += m.headH + gap;
  for (const auto& line : hint) {
    centred(r, SMALL_FONT_ID, y, line, m.contentW);
    y += m.smallH;
  }
  y += gap;
  const int bw = std::min(m.contentW, ui::px(260));
  for (int i = 0; i < n; ++i, y += kit::kSlot + gap) {
    const Box b{(m.W - bw) / 2, y, bw, kit::kSlot};
    if (i == 0) {
      flat::flatButton(r, b, UI_10_FONT_ID, str(p.emptyActions[i]));
    } else {
      r.drawRoundedRect(b.x, b.y, b.w, b.h, kit::kRingStroke, b.h / 2, true);
      centred(r, UI_10_FONT_ID, b.y + (b.h - m.bodyH) / 2, str(p.emptyActions[i]), b.w - b.h);
    }
    if (focused(p, p.emptyTargets[i])) focusRing(r, b);
    hits.add(p.emptyTargets[i], 0, b);
  }
}
}  // namespace

home::Hits BoBoHomeUi::draw(const GfxRenderer& r, const Page& p) {
  Hits hits;
  const Metrics m(r);
  drawTitleRow(r, p, hits);
  const int top = layout::contentTop(flat::kStripBottom);
  const int bottom = p.tabTop - kit::kClearance;
  if (p.emptyShelf) {
    drawEmpty(r, p, m, top, bottom, hits);
    return hits;
  }
  layout::FlowBlock blocks[kBlocks];
  plan(r, p, m, bottom - top, blocks);
  hits.screens = layout::flow(blocks, kBlocks, bottom - top, kit::kSectionGap);
  hits.screen = std::clamp(p.screen, 0, hits.screens - 1);
  for (int i = 0; i < kBlocks; ++i) {
    const auto& b = blocks[i];
    if (b.page != hits.screen || b.h <= 0) continue;
    const int y = top + b.y;
    switch (i) {
      case kContinue:
        drawContinue(r, p, m, y, hits);
        break;
      case kRecent:
        drawRecent(r, p, m, y, hits);
        break;
      case kGoal:
        drawGoal(r, p, m, y, b.h, hits);
        break;
      case kPill:
        drawPill(r, p, m, y, hits);
        break;
      case kWeek:
        drawWeek(r, p, m, y);
        break;
      case kStreak:
        drawStreak(r, p, m, y, hits);
        break;
      case kYear:
        drawYear(r, p, m, y, hits);
        break;
      case kSummary:
        drawSummary(r, p, m, y, hits);
        break;
      default:
        break;
    }
  }
  // C13: which screen this is, at the right edge.
  if (hits.screens > 1)
    flat::pageDots(r, m.W - (kit::kMargin + kit::kVDot) / 2, (top + bottom) / 2, hits.screens, hits.screen);
  return hits;
}
}  // namespace boboread
