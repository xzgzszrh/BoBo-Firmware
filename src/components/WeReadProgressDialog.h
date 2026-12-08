#pragma once

#include <GfxRenderer.h>
#include <HalDisplay.h>

#include <algorithm>
#include <cstdio>

#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"

namespace WeReadUi {

// Centered progress card: title, optional message, a capsule track and the
// percentage. Braun themes get the hairline card and floating fill of
// ui::chrome; the classic look keeps the double-bordered box.
inline void drawProgressDialog(GfxRenderer& renderer, const char* title, const char* subtitle, int percent,
                               bool displayNow = false) {
  namespace chrome = ui::chrome;
  const bool braun = chrome::braun();
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int side = braun ? chrome::kGrid * 3 : ui::px(24);
  const int boxW = std::min(ui::pick(380, 476), screenW - side * 2);
  const int boxH = ui::pick(130, 164);
  const int boxX = (screenW - boxW) / 2;
  const int boxY = (screenH - boxH) / 2;
  const int radius = braun ? chrome::kCardRadius : ui::px(8);
  percent = std::clamp(percent, 0, 100);

  renderer.fillRoundedRect(boxX, boxY, boxW, boxH, radius, Color::White);
  renderer.drawRoundedRect(boxX, boxY, boxW, boxH, braun ? chrome::kStroke : ui::pick(2, 2), radius, true);

  renderer.drawCenteredText(UI_10_FONT_ID, boxY + ui::px(16), title, true, EpdFontFamily::BOLD);
  if (subtitle && subtitle[0]) {
    const auto text = renderer.truncatedText(SMALL_FONT_ID, subtitle, boxW - side * 2);
    renderer.drawCenteredText(SMALL_FONT_ID, boxY + ui::px(44), text.c_str());
  }

  const int barInset = ui::pick(30, 38);
  const int barW = boxW - barInset * 2;
  const int barH = ui::pick(12, 14);
  const int barX = boxX + barInset;
  const int barY = boxY + ui::px(74);
  if (braun) {
    chrome::progressTrack(renderer, Rect{barX, barY, barW, barH}, percent);
  } else {
    renderer.drawRoundedRect(barX, barY, barW, barH, 1, barH / 2, true);
    if (percent > 0) {
      const int fillW = std::clamp((barW - 4) * percent / 100, 2, barW - 4);
      renderer.fillRoundedRect(barX + 2, barY + 2, fillW, barH - 4, barH / 2 - 2, Color::Black);
    }
  }

  char pctBuf[16];
  snprintf(pctBuf, sizeof(pctBuf), "%d%%", percent);
  renderer.drawCenteredText(SMALL_FONT_ID, boxY + ui::px(98), pctBuf);

  if (displayNow) {
    renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
  }
}

}  // namespace WeReadUi
