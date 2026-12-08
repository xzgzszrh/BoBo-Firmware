#include "WebSetupActivity.h"

#include <I18n.h>

#include <algorithm>

#include "WebSetupService.h"
#include "components/BoBoBrand.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/QrUtils.h"
void WebSetupActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}
void WebSetupActivity::loop() {
  if (!WebSetupService::busy()) {
    activityManager.goHome();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    WebSetupService::cancel();
    return;
  }
  RenderLock lock;
  char next[256] = {};
  WebSetupService::copyQr(next, sizeof(next));
  const bool verifying = WebSetupService::verifying();
  if (strcmp(next, qr_) || verifying != verifying_) {
    memcpy(qr_, next, sizeof(qr_));
    verifying_ = verifying;
    requestUpdate();
  }
}
void WebSetupActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth(), height = renderer.getScreenHeight();
  const int size = std::min(260, std::min(width - 2 * metrics.contentSidePadding, height - 300));
  const int top = (height - size) / 2 - 40;
  if (*qr_)
    QrUtils::drawQrCode(renderer, Rect{(width - size) / 2, top, size, size}, qr_);
  else
    BoBoBrand::drawLogo(renderer, (width - size) / 2, top, size);
  renderer.drawCenteredText(UI_12_FONT_ID, top + size + 24, (*qr_ ? tr(STR_SETUP_QR) : tr(STR_SETUP_TITLE)), true,
                            EpdFontFamily::BOLD);
  renderer.drawCenteredText(UI_10_FONT_ID, top + size + 65,
                            (verifying_ ? tr(STR_SETUP_VERIFY) : tr(STR_SETUP_COMPUTER)));
  renderer.drawCenteredText(SMALL_FONT_ID, height - 80, tr(STR_SETUP_USB));
  renderer.drawCenteredText(SMALL_FONT_ID, height - 44, tr(STR_SETUP_CANCEL));
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
