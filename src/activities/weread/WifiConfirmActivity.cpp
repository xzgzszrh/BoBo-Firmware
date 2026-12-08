#include "WifiConfirmActivity.h"

#include <I18n.h>

#include "CrossPointSettings.h"
#include "HalDisplay.h"
#include "HapticFeedback.h"
#include <bobo/net.h>

WifiConfirmActivity::WifiConfirmActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("WifiConfirm", renderer, mappedInput) {}

void WifiConfirmActivity::onEnter() {
  Activity::onEnter();

  const char* options[] = {tr(STR_WR_CONNECT_ONCE), tr(STR_WR_ENABLE_ONLINE), tr(STR_CANCEL)};
  const char* title = tr(STR_WR_WIFI_REQUIRED);
  const char* msg = tr(STR_WR_WIFI_ONCE_HINT);

  confirmPopup.showMessage(title, msg, options, 3, 0, [this](const int idx) {
    haptic_feedback::touchAction();
    ActivityResult res;
    if (idx == 0) {
      // Connect temporarily
      res.isCancelled = false;
      res.data = MenuResult{0};
    } else if (idx == 1) {
      // Permanently switch to online mode
      SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
      SETTINGS.saveToFile();
      bobo::net::request();
      res.isCancelled = false;
      res.data = MenuResult{1};
    } else {
      // Cancelled
      res.isCancelled = true;
    }
    setResult(std::move(res));
    finish();
  });

  requestUpdate(true);
}

void WifiConfirmActivity::render(RenderLock&& lock) {
  renderer.clearScreen();
  if (confirmPopup.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

void WifiConfirmActivity::loop() {
  if (confirmPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;

  // Dismissed without selection
  ActivityResult res;
  res.isCancelled = true;
  setResult(std::move(res));
  finish();
}
