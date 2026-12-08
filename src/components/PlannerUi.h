#pragma once

#include <GfxRenderer.h>

#include <string>
#include <vector>

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"
#include "planner/Agenda.h"
#include "planner/Planner.h"

// Drawing pieces shared by the screens that show BoBo 规划 data (the Today
// page, 事项, the item page): the shape grammar, agenda rows, wrapped text.
namespace plannerui {

// Five urgency stars, the first `filled` solid; `size` is one star's width.
// Returns the drawn width. (Today and 事项 mark importance with the lamp instead.)
int stars(const GfxRenderer& renderer, int x, int centerY, int filled, int size = ui::pickPx(9, 11));
inline int starsWidth(const int size = ui::pickPx(9, 11)) { return size * 5 + (size / 4) * 4; }

// Round check box of diameter d; checked = filled disc with a white tick.
void checkCircle(const GfxRenderer& renderer, int x, int y, int d, bool checked);

// ---- shape grammar ---------------------------------------------------------
// Row glyph, and the small one in chips and labels.
constexpr int kGlyphD = ui::pickPx(20, 26);
constexpr int kInlineGlyphD = ui::pickPx(12, 16);
// The indicator lamp (important) and the right-margin column it sits in.
constexpr int kLampD = ui::pickPx(9, 12);
constexpr int kLampW = ui::pickPx(20, 26);

// ○ □ ◇ ▮ of diameter d centred on (cx, cy): todo hollow (2 px), doing hollow
// with a centre dot, done solid with a tick. black = false draws it white (on
// a black chip); the tick and the hollow inside take the other colour.
void glyph(const GfxRenderer& renderer, planner::Glyph kind, planner::GlyphState state, int cx, int cy, int d,
           bool black = true);
// The lamp: a solid dot whose right edge is rightX, centred on cy.
void lamp(const GfxRenderer& renderer, int rightX, int cy, bool black = true);

// ---- agenda row: time | glyph | title + meta | lamp or pills ---------------
namespace agenda {
constexpr int kTimeW = ui::pickPx(48, 60);
constexpr int kGlyphGap = ui::pickPx(12, 15);
constexpr int kGap = ui::pickPx(6, 8);
constexpr int kPillH = ui::pickPx(30, 38);
constexpr int kPillGap = ui::pickPx(8, 10);
constexpr int kPillPad = ui::pickPx(14, 18);
// Text column, from the row's left edge.
constexpr int kTextInset = kTimeW + kGlyphD + kGlyphGap;
}  // namespace agenda

// What one row shows. Strings are borrowed for the draw.
struct AgendaLine {
  const char* time = "";
  const char* title = "";
  const char* meta = "";
  planner::Glyph glyph = planner::Glyph::Human;
  planner::GlyphState state = planner::GlyphState::Todo;
  bool important = false;
  // Pill pair on the right (needsReview: 好 / 不用; a reminder card: its
  // options); the first is the primary (black). nullptr = none.
  const char* pills[2] = {nullptr, nullptr};
  // Button-board cursor.
  bool selected = false;
};

// Where the row's targets landed: the whole row (open), the time + glyph
// columns (done / accept), the pills.
struct AgendaHit {
  Rect row, glyph;
  Rect pills[2];
  int pillCount = 0;
};

// max(touch minimum, UI_10 + SMALL lines + 2 gaps): 55 on the S3, 69 on the Plus.
int agendaRowHeight(const GfxRenderer& renderer);
AgendaHit agendaRow(const GfxRenderer& renderer, const AgendaLine& line, int x, int y, int width);
// The row's second line: the cloud's meta, else when · next step.
std::string metaOf(const planner::Row& row);
// A line for `row` (strings borrowed from it and `meta`).
AgendaLine lineOf(const planner::Row& row, const std::string& meta);

// Capsule outline with a divider: the 闪念胶囊 mark, w x h centred on cy.
void capsuleGlyph(const GfxRenderer& renderer, int x, int cy, int w = ui::pickPx(20, 26), int h = ui::pickPx(10, 13));
// Small downward caret ("▾": this label opens a picker) centred on (cx, cy).
void caret(const GfxRenderer& renderer, int cx, int cy, int half = ui::pickPx(5, 6));

// Lines of at most `width`: breaks between any two CJK characters and at
// spaces (Latin words stay whole unless longer than a line), keeps closing
// punctuation off a line's start; the last of maxLines is ellipsized.
std::vector<std::string> wrapLines(const GfxRenderer& renderer, int fontId, const std::string& text, int width,
                                   int maxLines, EpdFontFamily::Style style = EpdFontFamily::REGULAR);

// Wrapped text (wrapLines) from (x, y). Returns the height used.
int wrapped(const GfxRenderer& renderer, int fontId, int x, int y, int width, const std::string& text, int maxLines,
            EpdFontFamily::Style style = EpdFontFamily::REGULAR, bool black = true);

// One line, ellipsized to width.
void line(const GfxRenderer& renderer, int fontId, int x, int y, int width, const std::string& text,
          EpdFontFamily::Style style = EpdFontFamily::REGULAR, bool black = true);

// Draws a BMP fitted inside rect (aspect kept, centered). False when missing.
bool bitmapFit(const GfxRenderer& renderer, const std::string& path, const Rect& rect);

// A book cover in rect: the card-size render when it exists, else the shelf
// thumbnail (or fallbackBmp), else a placeholder with the title's first
// character. False when the card-size render is missing, so the caller can
// build it between renders (WeReadCoverUi::buildLargeCover) and redraw.
bool cover(const GfxRenderer& renderer, const std::string& bookDir, const std::string& fallbackBmp,
           const std::string& title, const Rect& rect);

}  // namespace plannerui
