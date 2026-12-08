#include "BraunTheme.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/input.h>

#include <algorithm>
#include <string>

#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/icons/blocks.h"
#include "components/icons/book.h"
#include "components/icons/bookmark.h"
#include "components/icons/folder.h"
#include "components/icons/hotspot.h"
#include "components/icons/library.h"
#include "components/icons/recent.h"
#include "components/icons/settings2.h"
#include "components/icons/transfer.h"
#include "components/icons/wifi.h"
#include "fontIds.h"

namespace chrome = ui::chrome;

namespace {
const uint8_t* menuIcon(const UIIcon icon) {
  switch (icon) {
    case UIIcon::Folder:
      return FolderIcon;
    case UIIcon::Book:
      return BookIcon;
    case UIIcon::Recent:
      return RecentIcon;
    case UIIcon::Settings:
      return Settings2Icon;
    case UIIcon::Transfer:
      return TransferIcon;
    case UIIcon::Library:
      return LibraryIcon;
    case UIIcon::Plugins:
    case UIIcon::Blocks:
      return BlocksIcon;
    case UIIcon::Wifi:
      return WifiIcon;
    case UIIcon::Hotspot:
      return HotspotIcon;
    case UIIcon::Bookmark:
      return BookmarkIcon;
    default:
      return nullptr;
  }
}
}  // namespace

void BraunTheme::drawHeader(const GfxRenderer& renderer, const Rect rect, const char* title, const char* subtitle,
                            const bool backButton) const {
  BaseTheme::drawHeader(renderer, rect, title, subtitle, backButton);
  // A titled band closes with a hairline across the content column; the
  // status-only strips (home, control center) stay open.
  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  if (title == nullptr || rect.height < metrics.headerHeight) return;
  const int inset = metrics.headerSidePadding;
  chrome::rule(renderer, rect.x + inset, rect.y + rect.height - chrome::kHairline - chrome::kGrid / 4,
               rect.width - inset * 2);
}

void BraunTheme::drawSubHeader(const GfxRenderer& renderer, const Rect rect, const char* label,
                               const char* rightLabel) const {
  // Section caption: small, letter-spaced, on a hairline.
  const int side = BraunMetrics::values.contentSidePadding;
  const int contentWidth = std::max(0, rect.width - side * 2);
  const int textY = chrome::textTop(renderer, SMALL_FONT_ID, rect.y, rect.height - chrome::kHairline);

  int labelWidth = contentWidth;
  if (rightLabel) {
    const auto right = renderer.truncatedText(SMALL_FONT_ID, rightLabel, contentWidth / 2);
    const int rightWidth = renderer.getTextWidth(SMALL_FONT_ID, right.c_str());
    renderer.drawText(SMALL_FONT_ID, rect.x + rect.width - side - rightWidth, textY, right.c_str());
    labelWidth = std::max(0, contentWidth - rightWidth - chrome::kGrid * 2);
  }
  if (label && labelWidth > 0) {
    if (chrome::sectionLabelWidth(renderer, label) <= labelWidth) {
      chrome::sectionLabel(renderer, rect.x + side, textY, label);
    } else {
      const auto text = renderer.truncatedText(SMALL_FONT_ID, label, labelWidth);
      renderer.drawText(SMALL_FONT_ID, rect.x + side, textY, text.c_str());
    }
  }
  chrome::rule(renderer, rect.x + side, rect.y + rect.height - chrome::kHairline, contentWidth);
}

void BraunTheme::drawButtonHints(GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                                 const char* btn4) const {
  if (bobo::input::hasTouch()) return;

  const GfxRenderer::Orientation originalOrientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);

  const int pageHeight = renderer.getScreenHeight();
  const int pageWidth = renderer.getScreenWidth();
  int viewTop = 0, viewRight = 0, viewBottom = 0, viewLeft = 0;
  renderer.getOrientedViewableTRBL(&viewTop, &viewRight, &viewBottom, &viewLeft);

  if constexpr (buttonui::kEnabled) {
    drawGuideBar(renderer, btn1, btn2, btn3, btn4, pageWidth, pageHeight - viewBottom);
    renderer.setOrientation(originalOrientation);
    return;
  }
  const int buttonWidth = ui::kLargeScreen ? pageWidth / 6 : ui::px(80);
  constexpr int pillHeight = BraunMetrics::values.buttonHintsHeight - chrome::kGrid;
  const int pillY = pageHeight - std::max(viewBottom, chrome::kGrid / 2) - pillHeight;
  // Hint centers as per-mille of the portrait width, level with the front keys.
  constexpr int buttonCentersPermille[] = {201, 380, 620, 799};
  // S3 boards: left edges measured on the 480- and 528-wide portrait panels.
  constexpr int narrowButtonPositions[] = {58, 146, 254, 342};
  constexpr int wideButtonPositions[] = {65, 157, 291, 383};
  const int* buttonPositions = pageWidth >= 528 ? wideButtonPositions : narrowButtonPositions;
  const char* labels[] = {btn1, btn2, btn3, btn4};
  const bool grayscale = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();
  const int textYOffset = (pillHeight - renderer.getLineHeight(SMALL_FONT_ID)) / 2;

  for (int i = 0; i < 4; ++i) {
    if (labels[i] == nullptr || labels[i][0] == '\0') continue;
    const int x = ui::kLargeScreen ? pageWidth * buttonCentersPermille[i] / 1000 - buttonWidth / 2 : buttonPositions[i];
    const Rect pill{x, pillY, buttonWidth, pillHeight};
    if (grayscale) {
      // Zero gray-plane bits leave the monochrome hint from the base pass intact.
      chrome::fillCapsule(renderer, pill, true);
      continue;
    }
    chrome::fillCapsule(renderer, pill, false);
    chrome::strokeCapsule(renderer, pill, chrome::kHairline);
    drawHintLabel(renderer, SMALL_FONT_ID, labels[i], x, buttonWidth, pillY, pillHeight, textYOffset);
  }

  renderer.setOrientation(originalOrientation);
}

// Button boards: a full-width bar of four cells over the four front keys,
// split by short rules; the confirm column (rightmost) is solid black. Labels
// arrive in hardware order and land in their key's column.
void BraunTheme::drawGuideBar(const GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                              const char* btn4, const int pageWidth, const int bottom) {
  const int barH = buttonui::kGuideBarHeight;
  const int top = bottom - barH;
  const int cellW = pageWidth / 4;
  const char* byHw[] = {btn1, btn2, btn3, btn4};
  const char* byColumn[4] = {nullptr, nullptr, nullptr, nullptr};
  for (int hw = 0; hw < 4; ++hw) byColumn[buttonui::kColumnOfHardwareKey[hw]] = byHw[hw];
  const bool grayscale = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();
  if (grayscale) return;  // the bar lives in the B/W base pass

  renderer.fillRect(0, top, pageWidth, barH, false);
  renderer.fillRect(0, top, pageWidth, chrome::kHairline * 2, true);
  const int textY = top + (barH - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
  for (int col = 0; col < 4; ++col) {
    const int x = col * cellW;
    const int w = col == 3 ? pageWidth - x : cellW;
    const char* label = byColumn[col];
    const bool primary = col == 3 && label != nullptr && label[0] != '\0';
    if (primary) renderer.fillRect(x, top + chrome::kHairline * 2, w, barH - chrome::kHairline * 2, true);
    if (col > 0 && !primary) renderer.fillRect(x, top + barH / 4, 1, barH / 2, true);
    if (label == nullptr || label[0] == '\0') continue;
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, label);
    renderer.drawText(SMALL_FONT_ID, x + (w - tw) / 2, textY, label, !primary);
  }
}

Rect BraunTheme::drawPopup(const GfxRenderer& renderer, const char* message) const {
  // Toast: a black capsule with white text, ringed in white so it separates
  // from whatever it floats over.
  const auto& metrics = BraunMetrics::values;
  const int screenWidth = renderer.getScreenWidth();
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  const int height = lineHeight + metrics.popupMarginY * 2;
  const int maxText = screenWidth - metrics.contentSidePadding * 2 - metrics.popupMarginX * 2;
  const auto text = renderer.truncatedText(UI_10_FONT_ID, message ? message : "", std::max(0, maxText));
  const int textWidth = renderer.getTextWidth(UI_10_FONT_ID, text.c_str());
  const int width = std::max(height * 2, textWidth + metrics.popupMarginX * 2);
  const int x = (screenWidth - width) / 2;
  const int y = static_cast<int>(renderer.getScreenHeight() * metrics.popupTopOffsetRatio);
  const int ring = metrics.popupFrameThickness;

  chrome::fillCapsule(renderer, Rect{x - ring, y - ring, width + ring * 2, height + ring * 2}, false);
  chrome::fillCapsule(renderer, Rect{x, y, width, height}, true);
  renderer.drawText(UI_10_FONT_ID, x + (width - textWidth) / 2, y + (height - lineHeight) / 2, text.c_str(), false);
  renderer.displayBuffer();
  return Rect{x, y, width, height};
}

void BraunTheme::fillPopupProgress(const GfxRenderer& renderer, const Rect& layout, const int progress) const {
  // A white bar along the capsule's straight run, under the text.
  const auto& metrics = BraunMetrics::values;
  const int barHeight = metrics.popupProgressBarHeight;
  const int barWidth = std::max(0, layout.width - layout.height);
  if (barWidth > 0) {
    const int barX = layout.x + layout.height / 2;
    const int barY = layout.y + layout.height - metrics.popupMarginY / 2 - barHeight / 2;
    const int fill = barWidth * std::clamp(progress, 0, 100) / 100;
    if (fill > 0) chrome::fillCapsule(renderer, Rect{barX, barY, std::max(fill, barHeight), barHeight}, false);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
