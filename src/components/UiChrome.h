#pragma once

#include <GfxRenderer.h>

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

// Shared shapes for the screens that draw their own chrome (app launcher, tab
// bar, control center, voice sheet, account page, progress dialog). Each helper
// takes its shape from the active theme: Braun themes (metrics.chromeStyle ==
// 1) get circular controls, capsule sliders, dot indicators and the grille
// texture; the classic look keeps rounded outlines. See docs/braun-ui.md.
namespace ui::chrome {

// Layout grid: 8 px on the S3 screens, 11 px on the Plus.
inline constexpr int kGrid = pickPx(8, 10);
// Rules, separators and quiet outlines. 1 px breaks up on the Plus glass.
inline constexpr int kHairline = pickPx(1, 2);
// Outline of controls (buttons, tiles, cards that carry an action).
inline constexpr int kStroke = 2;
inline constexpr int kCardRadius = px(14);
inline constexpr int kSmallRadius = px(8);
// Minimum touch target: 48 px on the S3 screens, 67 px on the Plus.
inline constexpr int kTouch = px(48);
// Page and tab indicator dot.
inline constexpr int kDot = pickPx(6, 8);
// Speaker-grille texture: kGrilleDot square dots every kGrillePitch px.
inline constexpr int kGrillePitch = pickPx(6, 8);
inline constexpr int kGrilleDot = 2;
// Letter spacing of section labels.
inline constexpr int kLabelTracking = pickPx(1, 2);
// Disclosure chevron: half its height, and its drawn width (arm + stroke).
inline constexpr int kChevronHalf = pickPx(6, 8);
inline constexpr int kChevronWidth = kChevronHalf + kStroke + 1;

// True when the active theme draws Braun chrome.
bool braun();

void fillCircle(const GfxRenderer& renderer, int x, int y, int diameter, bool black = true);
void strokeCircle(const GfxRenderer& renderer, int x, int y, int diameter, int stroke = kStroke, bool black = true);
// Stadium along the rect's long axis.
void fillCapsule(const GfxRenderer& renderer, const Rect& rect, bool black = true);
void strokeCapsule(const GfxRenderer& renderer, const Rect& rect, int stroke = kStroke, bool black = true);
void rule(const GfxRenderer& renderer, int x, int y, int width, int thickness = kHairline, bool black = true);
// Dot lattice clipped to the rect; capsule = also clip to the rect's stadium.
void grille(const GfxRenderer& renderer, const Rect& rect, bool capsule = false, int pitch = kGrillePitch);
// White surface with the card radius; outline = hairline border.
void card(const GfxRenderer& renderer, const Rect& rect, bool outline = true, int radius = kCardRadius);

// Control surface for a tile or button: Braun draws a circle (square rects)
// or capsule, the classic look a rounded rect with classicRadius. Active =
// filled black (draw its content in white).
void controlSurface(const GfxRenderer& renderer, const Rect& rect, bool active, int classicRadius);
// Horizontal page indicator centered in band: Braun dots, classic rings.
void pageDots(const GfxRenderer& renderer, const Rect& band, int count, int active);
// Small letter-spaced caption for section headings.
void sectionLabel(const GfxRenderer& renderer, int x, int y, const char* text, bool black = true);
int sectionLabelWidth(const GfxRenderer& renderer, const char* text);
// Capsule track with a left-anchored fill. onBlack draws white on a black surface.
void progressTrack(const GfxRenderer& renderer, const Rect& rect, int percent, bool onBlack = false);
// Capsule with a centered single-line label: solid = black with white text,
// otherwise white with a stroke-wide outline.
void pill(const GfxRenderer& renderer, const Rect& rect, int fontId, const char* label, bool solid,
          int stroke = kStroke);
// Pill width that fits label in fontId with the standard side padding.
int pillWidth(const GfxRenderer& renderer, int fontId, const char* label);
// "Opens a page" chevron, kChevronWidth wide, its right edge at rightX and
// vertically centered on centerY.
void chevron(const GfxRenderer& renderer, int rightX, int centerY, bool black = true);
// Top-left y that centers fontId's line box in a band.
int textTop(const GfxRenderer& renderer, int fontId, int bandY, int bandHeight);

// Segmented capsule (事项's 日 | 月): a stroked
// capsule split into `count` equal segments; the selected one is a black
// capsule with white text. segmentRect is segment i's share of rect.
void segmented(const GfxRenderer& renderer, const Rect& rect, const char* const* labels, int count, int selected,
               int fontId);
Rect segmentRect(const Rect& rect, int count, int index);
// Legend chip that is also a filter: outlined capsule, selected = black with
// white text. `leading` leaves room before the label for a glyph the caller
// draws (at rect.x + kChipPad); chipWidth fits label + leading.
inline constexpr int kChipPad = pickPx(12, 15);
int chipWidth(const GfxRenderer& renderer, int fontId, const char* label, int leading = 0);
void chip(const GfxRenderer& renderer, const Rect& rect, int fontId, const char* label, bool selected, int leading = 0);

}  // namespace ui::chrome
