#include "WeReadReadingTimeConsentActivity.h"

#include <HalDisplay.h>
#include <I18n.h>

void WeReadReadingTimeConsentActivity::onEnter() {
  Activity::onEnter();
  ActivityResult cancelled;
  cancelled.isCancelled = true;
  setResult(std::move(cancelled));
  const char* options[] = {tr(STR_CANCEL), tr(STR_CFG_TIME_RISK_ACCEPT)};
  popup.showMessage(tr(STR_CFG_TIME_RISK_TITLE), tr(STR_CFG_TIME_RISK_BODY), options, 2, 0, [this](int index) {
    ActivityResult result;
    result.isCancelled = index != 1;
    setResult(std::move(result));
    finish();
  });
  requestUpdate(true);
}

void WeReadReadingTimeConsentActivity::loop() {
  if (popup.handleInput(mappedInput, [this] { requestUpdate(); })) return;

  // Back and outside taps dismiss without accepting the risk.
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void WeReadReadingTimeConsentActivity::render(RenderLock&& lock) {
  renderer.clearScreen();
  if (popup.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}
