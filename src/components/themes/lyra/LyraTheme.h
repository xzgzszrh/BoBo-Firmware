#pragma once

#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

class GfxRenderer;

// Lyra theme metrics (zero runtime cost), sized for the 684x1216 ~297 PPI
// panel (docs/eink4-plus-ui.md).
namespace LyraMetrics {
constexpr ThemeMetrics values = {.batteryWidth = ui::pickPx(16, 20),
                                 .batteryHeight = ui::pickPx(12, 15),
                                 // Shared anchor for every header band, including the cover-grid
                                 // home's status band; roomy enough that the strip clears the edge.
                                 .topPadding = ui::pickPx(10, 12),
                                 .batteryBarHeight = ui::pickPx(20, 26),
                                 .headerHeight = ui::pickPx(84, 100),
                                 .verticalSpacing = ui::pickPx(16, 20),
                                 .previewPadding = ui::pickPx(12, 14),
                                 .previewHeightPercent = 30,
                                 .contentSidePadding = ui::pickPx(20, 24),
                                 .listRowHeight = ui::pickPx(40, 50),
                                 .listWithSubtitleRowHeight = ui::pickPx(60, 74),
                                 .listRowGap = 0,
                                 .listRowRadius = ui::pickPx(6, 8),
                                 .listInset = ui::pickPx(20, 24),
                                 .listSidePadding = ui::pickPx(8, 10),
                                 .listSelectionStyle = 1,  // light pill
                                 .listScrollWidth = ui::pickPx(4, 6),
                                 .listScrollSide = 0,
                                 .listTitleBold = false,
                                 .headerSidePadding = ui::pickPx(18, 22),
                                 .headerUnderlineSize = ui::pickPx(3, 4),
                                 .headerTitleAlign = 0,  // left
                                 .headerBatterySide = 0,
                                 .headerClockCentered = false,
                                 .tabSpacing = ui::pickPx(8, 10),
                                 .tabBarHeight = ui::pickPx(48, 60),
                                 .scrollBarWidth = ui::pickPx(4, 6),
                                 .scrollBarRightOffset = ui::pickPx(5, 6),
                                 .buttonHintsHeight = ui::pickPx(40, 50),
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
                                 .popupTopOffsetRatio = 0.165f,
                                 .popupMarginX = ui::pickPx(16, 20),
                                 .popupMarginY = ui::pickPx(12, 14),
                                 .popupFrameThickness = 2,
                                 .popupCornerRadius = ui::pickPx(6, 8),
                                 .popupTextBold = false,
                                 .popupTextInverted = false,
                                 .popupTextBaselineOffsetY = -2,
                                 .popupProgressBarHeight = ui::pickPx(4, 6),
                                 .popupProgressDrawOutline = false,
                                 .popupProgressClampPercent = false,
                                 .popupProgressFillInverted = false,
                                 .popupProgressOutlineInverted = false,
                                 .optionPopupItemSpacing = ui::pickPx(8, 10),
                                 .optionPopupInnerPadding = ui::pickPx(20, 24),
                                 .optionPopupSelectionVPadding = ui::pickPx(12, 14),
                                 .optionPopupDialogSideMargin = ui::pickPx(20, 24),
                                 .textFieldHorizontalPadding = ui::pickPx(6, 8),
                                 .textFieldNormalThickness = ui::pickPx(1, 2),
                                 .textFieldCursorThickness = ui::pickPx(3, 4),
                                 .textFieldLineEndOffset = 0,
                                 .controlRadius = ui::pickPx(6, 8),
                                 .sheetRadius = ui::pickPx(6, 8),
                                 .capsuleRadius = ui::pickPx(6, 8)};
}  // namespace LyraMetrics

class LyraTheme : public BaseTheme {
 public:
  // Component drawing methods
  void fillBatteryIcon(const GfxRenderer& renderer, Rect rect, uint16_t percentage) const override;
  void drawSubHeader(const GfxRenderer& renderer, Rect rect, const char* label,
                     const char* rightLabel = nullptr) const override;
  void drawButtonHints(GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                       const char* btn4) const override;
  void drawSideButtonHints(const GfxRenderer& renderer, const char* topBtn, const char* bottomBtn) const override;
};
