#pragma once

#include <GfxRenderer.h>

#include <cstdint>
#include <string>
#include <vector>

#include "BoBoFlatLayout.h"
#include "BoBoGauge.h"
#include "BoBoGoal.h"
#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

namespace freeink {
struct Icon;
}

// BoBo阅读's flat look (BoBoOS 2.6, the round-3 design
// mockups).
// No frames, rules or outlines: covers carry a 2 px drop shadow, the current tab
// or filter is a solid underline, icon rows are glyphs in equal slots. Every
// value below is (S3 3.97", Plus 4.7") in logical pixels.
//
// 2.5.5 adds the Books kit (the Apple
// Books layout on e-ink): round buttons, cards, the floating labelled tab bar,
// the goal gauge. BoBo阅读 is the design system's one exception that may draw
// those (DESIGN-SYSTEM.md, "BoBo阅读 · Books"). All 1-bit; the only grey is the
// gauge's dotted track.
//
// Pure drawing on GfxRenderer: nothing here reads the card or handles input.
namespace boboread::flat {

// Side margin, the status strip's drawn bottom (the pages measure their own
// gaps from here) and the covers' drop shadow: BoBoFlatLayout.h.
using layout::kMargin;
using layout::kShadow;
using layout::kStripBottom;
// Icon-only action slot (touch minimum).
inline constexpr int kSlot = ui::pick(48, 56);
// Bottom tab bar: icons only, the current one underlined.
inline constexpr int kTabH = ui::pick(56, 70);
inline constexpr int kTabInset = ui::pick(6, 10);  // bar bottom above the screen edge (touch boards)
inline constexpr int kTabUnderlineH = ui::pick(2, 3);
inline constexpr int kTabUnderlineGap = ui::pick(6, 8);
// Progress: a thin track with a thick fill from the left.
inline constexpr int kTrackH = ui::pick(1, 2);
inline constexpr int kFillH = ui::pick(4, 6);

using Box = layout::Box;

inline Rect toRect(const Box& b) { return Rect{b.x, b.y, b.w, b.h}; }

// --- text ----------------------------------------------------------------------
// `y` is the top of the line box (GfxRenderer::drawText: baseline = y + ascender).
int textWidth(const GfxRenderer& r, int font, const std::string& s);
void drawText(const GfxRenderer& r, int font, int x, int y, const std::string& s, bool black = true);
// Drops trailing characters until text + "…" fits (GfxRenderer::truncatedText).
std::string truncate(const GfxRenderer& r, int font, const std::string& s, int width);
// Greedy wrap: CJK breaks between any two characters, Latin words stay whole
// unless longer than the line, no closing punctuation at a line start; the
// last allowed line is ellipsized. `balance`: when the text fits and its last
// line would hold one CJK character, one more moves down from the line above.
std::vector<std::string> wrap(const GfxRenderer& r, int font, const std::string& s, int width, int maxLines,
                              bool balance = false);

// --- shapes ------------------------------------------------------------------------
// The 2 px drop shadow at the right and bottom of a cover (what shows of an
// offset black rect behind it; the cover area itself is left untouched).
void shadow(const GfxRenderer& r, const Box& cover);
// No-art cover: white with a black false spine at the left, the title from the
// top-left (padded, <= titleLines) and the author at the bottom (`author` null
// or empty: none). The shadow is the caller's.
void placeholder(const GfxRenderer& r, const Box& cover, const std::string& title, const std::string& author,
                 int spine, int pad, int titleFont, int titleLines);
// Full-width thin track and a thick fill from the left; `fillY` is the fill's
// top, the track is centred on it.
void progressBar(const GfxRenderer& r, int x, int fillY, int w, int permille, int trackH = kTrackH,
                 int fillH = kFillH);
// Solid rounded button (radius = h / 2) with a centred white label; no outline.
void flatButton(const GfxRenderer& r, const Box& b, int font, const std::string& label, bool inverted = false);

// --- icons -------------------------------------------------------------------------
// Icon centred in a slot (C division, like ReaderToolbarUi's glyphBox); its
// ink in `black` (false: white bits for black bands). Returns the icon cell.
Box iconInSlot(const GfxRenderer& r, const freeink::Icon& icon, const Box& slot, bool black = true);
// Ink columns of an icon: first and one past the last inked column.
void iconInkColumns(const freeink::Icon& icon, int& left, int& right);
// Slot whose centred icon puts its leftmost (alignLeft) or rightmost ink on edgeX.
Box opticalSlot(const freeink::Icon& icon, int edgeX, int y, int w, int h, bool alignLeft);
// Icon-only tab bar of `count` equal slots across [x, x + width) ending at
// `bottom`: icons centred, the selected one underlined. Returns slot i's box.
void tabBar(const GfxRenderer& r, const freeink::Icon* const* icons, int count, int selected, int x, int width,
            int bottom, int height);
Box tabSlot(int index, int count, int x, int width, int bottom, int height);

// === Books kit (2.5.5) =============================================================
namespace kit = layout::kit;

// C1: the page's big title, vertically centred in the title row, at the
// margin; `font` is the title face (titleFont(), UI_12 where it is missing).
// The title is set heavy (struck twice, 1 px apart). `aside` (SMALL, e.g.
// "14 本 · 在读") follows on its baseline. Nothing passes `right`.
void largeTitle(const GfxRenderer& r, int font, const layout::TitleRow& row, const std::string& title,
                const std::string& aside, int right);

// C2: round buttons. Ring: an outlined disc, black glyph (page headers);
// Solid: a black disc, white glyph (pressed, focused, selected).
enum class Round : uint8_t { Ring, Solid };
enum class Glyph : uint8_t { None, More, Back, Sort, Close, List, Bookmark, BookmarkOn, Check };
void roundButton(const GfxRenderer& r, const Box& slot, Round style, const freeink::Icon* icon,
                 Glyph glyph = Glyph::None);
// "…": three dots centred on (cx, cy).
void moreDots(const GfxRenderer& r, int cx, int cy, bool black = true);
// A heading with a chevron after it ("之前读过 ›"); returns the drawn width.
int headingChevron(const GfxRenderer& r, int font, int x, int y, const std::string& text);

// C3: a card: white, a kCardStroke outline with the card radius and the
// kShadow drop shadow at the right and bottom. Focused (button boards): a
// heavy outline. A card cut by the screen's right edge just runs off it.
void card(const GfxRenderer& r, const Box& b, bool focused = false);

// C8: a black capsule with one or two centred white lines (UI_10, SMALL).
void pill(const GfxRenderer& r, const Box& b, const std::string& line1, const std::string& line2 = {},
          bool focused = false);

// C11: the floating tab bar: a white capsule with a stroked edge; each slot an
// icon over a SMALL label; the current one an inset black capsule in white ink.
void floatingTabBar(const GfxRenderer& r, const layout::TabBar& bar, const freeink::Icon* const* icons,
                    const char* const* labels, int selected);

// C13: page dots stacked at the right edge, centred on cy; the current one solid.
void pageDots(const GfxRenderer& r, int x, int cy, int count, int active);

// C6 / C7: a ring raster (BoBoGauge.h): fill black, track a dotted light grey.
void ring(const GfxRenderer& r, const gauge::Ring& ring);

// C9: a week dot centred in `slot`: met = a black disc, white label; today
// still open = a heavy ring, heavy label; a missed day = a thin ring; later
// days = the label alone.
void weekDot(const GfxRenderer& r, const Box& slot, int diameter, const std::string& label, goal::Dot state);

// C10: the "新" tag: a small black capsule, white SMALL text, its top-left at
// (x, y). Returns its box.
Box newBadge(const GfxRenderer& r, int x, int y, const std::string& label);

// The tab bar's / search field's magnifier: 24 px (S3), 32 px (Plus).
const freeink::Icon& searchIcon();

// C12: the search field: a stroked capsule, the magnifier, then the query
// (or the hint while there is none).
void searchField(const GfxRenderer& r, const Box& b, const std::string& text, bool focused = false);

// A thin stroked rounded rectangle with a centred number (今年读过's empty slot).
void emptySlot(const GfxRenderer& r, const Box& b, int digitsFont, int n);

}  // namespace boboread::flat
