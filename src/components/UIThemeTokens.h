#pragma once
#include <bobo/input.h>
#include <FreeInkUIGfxRenderer.h>

#include "UITheme.h"
#include "UiDensity.h"

// Merges the active UITheme's shape (row gaps, radii, insets, selection
// style) with the uiScale-derived sizes into FreeInkUI theme tokens: the
// theme says what lists look like, the scale says how big they are.
// Everything read here is plain data from ThemeMetrics — the same values an
// SD-card theme file will eventually supply.
inline freeink::ui::ThemeTokens uiThemeTokens(const freeink::ui::GfxRendererTarget& target) {
  namespace fui = freeink::ui;
  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();

  fui::ThemeTokens tokens = fui::themeTokensForLineHeight(target.lineHeight(fui::GfxRendererTarget::FONT_BODY));
  // Button-device lists retain the theme's preferred density. The SDK still
  // grows individual rows for wrapping, subtitles and icons.
  if (!bobo::input::boardHasTouch()) tokens.listMinRowHeight = static_cast<int16_t>(metrics.listRowHeight);
  tokens.listRowGap = static_cast<int16_t>(metrics.listRowGap);
  tokens.listRowRadius = static_cast<uint8_t>(metrics.listRowRadius);
  tokens.listInset = static_cast<int16_t>(metrics.listInset);
  tokens.listSidePadding = static_cast<int16_t>(metrics.listSidePadding);
  tokens.listSelectionStyle = static_cast<fui::SelectionStyle>(metrics.listSelectionStyle);
  tokens.listScrollWidth = static_cast<int16_t>(metrics.listScrollWidth);
  tokens.listScrollSide = static_cast<uint8_t>(metrics.listScrollSide);
  // No extra scroll-track inset: the bezel is already compensated once at the
  // frame level (GfxRendererTarget::deviceContext() feeds the board's
  // viewable insets into the fui safe area, and every list band derives from
  // safeRect()). Adding the same inset here doubled the compensation and
  // floated the track a full bezel-width inside the visible edge.
  tokens.listScrollInset = 0;
  // Plus touch spacing; S3 and button boards keep the SDK defaults.
  if constexpr (ui::kLargeScreen) {
    constexpr int16_t MIN_TOUCH_SIZE = ui::plusUnit(56);
    if (tokens.minTouchSize < MIN_TOUCH_SIZE) tokens.minTouchSize = MIN_TOUCH_SIZE;
    tokens.listTouchMinRowHeight = ui::plusUnit(70);
    tokens.listTouchRowPaddingY = ui::plusUnit(10);
    tokens.listTouchRowGap = ui::plusUnit(8);
    tokens.spaceMd = ui::plusUnit(10);
    tokens.spaceLg = ui::plusUnit(20);
  }
  // Screen::header()/status() band height. Without this the SDK's
  // line-height-derived default applies and fui-drawn headers (OPDS) come out
  // a different height than every GUI.drawHeader band.
  tokens.headerHeight = static_cast<int16_t>(metrics.headerHeight);
  tokens.headerSidePadding = static_cast<int16_t>(metrics.headerSidePadding);
  tokens.headerUnderline = static_cast<uint8_t>(metrics.headerUnderlineSize);
  tokens.headerTitleAlign = static_cast<fui::TextAlign>(metrics.headerTitleAlign);
  // Control-panel shape (sheet corners, tiles, step buttons, capsule slider),
  // so the control center follows the theme like every list and header does.
  tokens.controlRadius = static_cast<uint8_t>(metrics.controlRadius);
  tokens.sheetRadius = static_cast<uint8_t>(metrics.sheetRadius);
  tokens.capsuleRadius = static_cast<uint8_t>(metrics.capsuleRadius);
  tokens.bodyText.bold = metrics.listTitleBold;

  // Control styling (Braun): outlined capsule buttons that fill black when
  // selected or pressed, rounded outlined text fields, a black button cursor
  // instead of the gray dither, hairlines between list rows.
  const auto black = fui::Paint::solid(fui::Color::Black);
  const auto white = fui::Paint::solid(fui::Color::White);
  if (metrics.controlStroke > 0) {
    const auto stroke = static_cast<uint8_t>(metrics.controlStroke);
    const auto radius = static_cast<uint8_t>(metrics.buttonRadius);
    fui::StyleSet& button = tokens.button;
    button.normal = fui::BoxStyle{white, black, black, stroke, radius, fui::CornersAll};
    button.selected = fui::BoxStyle{black, white, black, stroke, radius, fui::CornersAll};
    button.active = button.selected;
    button.focused =
        metrics.solidFocus
            ? button.selected
            : fui::BoxStyle{fui::Paint::dither(fui::Color::LightGray), black, black, stroke, radius, fui::CornersAll};
    button.disabled = fui::BoxStyle{white,
                                    fui::Paint::dither(fui::Color::LightGray),
                                    fui::Paint::dither(fui::Color::LightGray),
                                    stroke,
                                    radius,
                                    fui::CornersAll};
    const auto fieldRadius = static_cast<uint8_t>(metrics.listRowRadius);
    tokens.textField.normal.border = black;
    tokens.textField.normal.borderWidth = stroke;
    tokens.textField.normal.radius = fieldRadius;
    tokens.textField.selected.border = black;
    tokens.textField.selected.borderWidth = static_cast<uint8_t>(stroke * 2);
    tokens.textField.selected.radius = fieldRadius;
  }
  if (metrics.solidFocus) {
    tokens.listRow.focused = tokens.listRow.selected;
  }
  if (metrics.listSeparators) tokens.listSeparator = black;
  return tokens;
}
