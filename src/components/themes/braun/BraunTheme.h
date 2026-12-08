#pragma once

#include "components/ButtonDevice.h"
#include "components/UiDensity.h"
#include "components/themes/lyra/LyraTheme.h"

class GfxRenderer;

// Braun theme ("less but better", after the BoBoCloud website): white matte
// surfaces, rounded rectangles, circular controls, a strict 8 px grid (11 px
// on the Plus) and exactly one accent, solid black, for the selected or
// primary element. The 25% dot texture doubles as the speaker grille.
// docs/braun-ui.md lists the tokens and components.
namespace BraunMetrics {
constexpr ThemeMetrics values = {.batteryWidth = ui::pickPx(16, 20),
                                 .batteryHeight = ui::pickPx(12, 14),
                                 .topPadding = ui::pickPx(10, 12),
                                 .batteryBarHeight = ui::pickPx(20, 26),
                                 .headerHeight = ui::pickPx(84, 100),
                                 .verticalSpacing = ui::pickPx(16, 20),
                                 .previewPadding = ui::pickPx(12, 14),
                                 .previewHeightPercent = 30,
                                 // Three grid units: 24 px / 34 px.
                                 .contentSidePadding = ui::pickPx(24, 30),
                                 .listRowHeight = ui::pickPx(48, 60),
                                 .listWithSubtitleRowHeight = ui::pickPx(64, 80),
                                 .listRowGap = 0,
                                 // Black selection pill.
                                 .listRowRadius = ui::px(14),
                                 // Row inset + text inset land the label on the content padding line.
                                 .listInset = ui::pickPx(16, 20),
                                 .listSidePadding = ui::pickPx(8, 10),
                                 .listSelectionStyle = 0,  // invert fill: black pill, white text
                                 // No SDK track: UiListActivity draws a short thumb only while a list scrolls.
                                 .listScrollWidth = 0,
                                 .listScrollSide = 0,
                                 .listTitleBold = false,
                                 .headerSidePadding = ui::pickPx(24, 30),
                                 .headerUnderlineSize = ui::pickPx(1, 2),
                                 .headerTitleAlign = 0,  // left
                                 .headerBatterySide = 0,
                                 .headerClockCentered = false,
                                 .tabSpacing = ui::pickPx(8, 10),
                                 .tabBarHeight = ui::pickPx(48, 60),
                                 .scrollBarWidth = ui::pickPx(2, 4),
                                 .scrollBarRightOffset = ui::pickPx(4, 6),
                                 .buttonHintsHeight = buttonui::kEnabled ? buttonui::kGuideBarHeight : ui::pickPx(40, 50),
                                 .sideButtonHintsWidth = ui::pickPx(30, 38),
                                 .progressBarHeight = ui::pickPx(16, 20),
                                 .progressBarMarginTop = 1,
                                 .statusBarHorizontalMargin = ui::pickPx(5, 6),
                                 // Text lane of the reader status bar: one SMALL_FONT_ID line.
                                 .statusBarVerticalMargin = ui::pickPx(19, 24),
                                 .keyboardKeyHeight = ui::pickPx(56, 70),
                                 .keyboardKeySpacing = 0,
                                 .keyboardCenteredText = false,
                                 .keyboardVerticalOffset = -ui::pickPx(7, 8),
                                 .keyboardTextFieldWidthPercent = 85,
                                 .keyboardWidthPercent = 94,
                                 // Toasts: a black capsule a little below the header band.
                                 .popupTopOffsetRatio = 0.15f,
                                 .popupMarginX = ui::pickPx(24, 30),
                                 .popupMarginY = ui::pickPx(12, 16),
                                 .popupFrameThickness = 2,
                                 // Dialog cards (OptionPopup); the toast capsule derives its own radius.
                                 .popupCornerRadius = ui::px(16),
                                 .popupTextBold = false,
                                 .popupTextInverted = false,
                                 .popupTextBaselineOffsetY = -2,
                                 .popupProgressBarHeight = ui::pickPx(4, 6),
                                 .popupProgressDrawOutline = false,
                                 .popupProgressClampPercent = true,
                                 .popupProgressFillInverted = false,
                                 .popupProgressOutlineInverted = false,
                                 .optionPopupItemSpacing = ui::pickPx(8, 10),
                                 .optionPopupInnerPadding = ui::pickPx(24, 30),
                                 .optionPopupSelectionVPadding = ui::pickPx(12, 14),
                                 .optionPopupDialogSideMargin = ui::pickPx(24, 30),
                                 .textFieldHorizontalPadding = ui::pickPx(8, 10),
                                 .textFieldNormalThickness = ui::pickPx(1, 2),
                                 .textFieldCursorThickness = ui::pickPx(2, 4),
                                 .textFieldLineEndOffset = 0,
                                 .controlRadius = ui::px(14),
                                 .sheetRadius = ui::px(16),
                                 .capsuleRadius = 255,
                                 .buttonRadius = 255,
                                 .controlStroke = 2,
                                 .solidFocus = true,
                                 .listSeparators = true,
                                 .listSlideToggles = true,
                                 .chromeStyle = 1};
}  // namespace BraunMetrics

class BraunTheme : public LyraTheme {
 public:
  void drawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle = nullptr,
                  bool backButton = true) const override;
  void drawSubHeader(const GfxRenderer& renderer, Rect rect, const char* label,
                     const char* rightLabel = nullptr) const override;
  void drawButtonHints(GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                       const char* btn4) const override;
  Rect drawPopup(const GfxRenderer& renderer, const char* message) const override;
  void fillPopupProgress(const GfxRenderer& renderer, const Rect& layout, int progress) const override;

 private:
  static void drawGuideBar(const GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                           const char* btn4, int pageWidth, int bottom);
};
