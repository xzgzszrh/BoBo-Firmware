#pragma once

#include <GfxRenderer.h>

#include "activities/MainTab.h"
#include "components/UiDensity.h"

// Drawing vocabulary of the 微信读书 app, after the official e-ink client:
// a quiet status strip, a capsule search field, serif section headings over a
// hairline, outline pills, circle-framed row icons. Sizes come from the
// official layout (582 px reference width) scaled to the two screens.
namespace wrui {

inline constexpr int kSide = ui::pick(16, 22);
inline constexpr int kSearchH = ui::pick(36, 50);
inline constexpr int kPillH = ui::pick(26, 36);
inline constexpr int kSectionGap = ui::pick(14, 20);

// Status strip: clock left, battery right. Returns the y below it.
int drawStatus(const GfxRenderer& renderer);

// Capsule search field with a magnifier. Returns its rect.
Rect drawSearch(const GfxRenderer& renderer, int y, const char* placeholder);

// Serif heading at x=kSide with an optional right-aligned pill, a hairline
// beneath. Returns the y below the hairline; `pill` gets the pill's rect.
int drawSection(const GfxRenderer& renderer, int y, const char* title, const char* pillLabel = nullptr,
                Rect* pill = nullptr);

// Outline (or solid) pill whose right edge is at `right`, vertically centred
// on `centerY`. Returns its rect.
Rect drawPill(const GfxRenderer& renderer, int right, int centerY, const char* label, bool solid = false);

// Text in a bold weight: the UI fonts carry one, the serif heading font is
// struck twice.
void drawBold(const GfxRenderer& renderer, int fontId, int x, int y, const char* text, bool black = true);

void chevronRight(const GfxRenderer& renderer, int rightX, int centerY);

enum class Glyph : uint8_t { Account, Stats, Reader, Settings, Download, Cloud, Home };
// A row icon: a thin circle with a small line glyph inside.
void circleIcon(const GfxRenderer& renderer, int x, int y, int size, Glyph glyph);

// Serif fonts on the built-in 方正中雅宋, loaded on first use while the app is
// open and released when it closes. attach() once from an app screen.
void attach(GfxRenderer& renderer);
int headingFont();  // section headings
int displayFont();  // the reader's name on 我
void releaseFonts();

bool contains(const Rect& rect, int x, int y);

}  // namespace wrui
