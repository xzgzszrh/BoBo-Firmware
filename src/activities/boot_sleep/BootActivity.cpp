#include "BootActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>

#include "components/BoBoBrand.h"
#include "fontIds.h"

void BootActivity::onEnter() {
  Activity::onEnter();

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  // The lockup (the capsule key + BoBo) across the middle, about half the page wide.
  const int height = std::max(32, std::min(pageWidth, pageHeight) * 15 / 100);
  const int width = BoBoBrand::lockupWidth(height);
  const int top = (pageHeight - height) / 2 - 24;
  BoBoBrand::drawLockup(renderer, (pageWidth - width) / 2, top, height);
  renderer.drawCenteredText(UI_10_FONT_ID, top + height + 40, tr(STR_BOOTING));
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight - 30, CROSSPOINT_VERSION);
  renderer.displayBuffer();
}
