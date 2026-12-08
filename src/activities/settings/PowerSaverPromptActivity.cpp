#include "PowerSaverPromptActivity.h"

#include <HalDisplay.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <bobo/net.h>
#include <bobo/time.h>

#include "HapticFeedback.h"
#include "NetworkStartup.h"
#include "activities/ActivityManager.h"
#include "activities/settings/SettingsActivity.h"

namespace {
bool shown = false;  // main loop only: one prompt at a time
}  // namespace

PowerSaverPromptActivity::PowerSaverPromptActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("PowerSaverPrompt", renderer, mappedInput) {}

void PowerSaverPromptActivity::tick(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  if (shown || !activityManager.canPushPrompt()) return;
  if (!NetworkStartup::takeSaverQuestion(bobo::time::millis())) return;
  auto prompt = makeUniqueNoThrow<PowerSaverPromptActivity>(renderer, mappedInput);
  if (!prompt) {
    LOG_ERR("PWR", "OOM: power saver prompt");
    return;
  }
  LOG_INF("PWR", "Network refused under ultra power saving: asking");
  activityManager.pushActivity(std::move(prompt));
}

void PowerSaverPromptActivity::onEnter() {
  Activity::onEnter();
  shown = true;
  const char* options[] = {tr(STR_POWER_SAVER_ALLOW_ONCE), tr(STR_POWER_SAVER_OPEN_SETTINGS), tr(STR_CANCEL)};
  popup_.showMessage(tr(STR_POWER_SAVER_ASK_TITLE), tr(STR_POWER_SAVER_ASK_MSG), options, 3, 0, [this](const int idx) {
    haptic_feedback::touchAction();
    if (idx == 0) {
      LOG_INF("PWR", "Ultra power saving: network allowed until the next lock");
      NetworkStartup::allowWhileAwake();
      bobo::net::request();  // the page's held leases join now (NetworkStartup::tick)
      finish();
    } else if (idx == 1) {
      openSettings();
    } else {
      dismiss();
    }
  });
  requestUpdate(true);
}

void PowerSaverPromptActivity::onExit() {
  shown = false;
  Activity::onExit();
}

void PowerSaverPromptActivity::openSettings() {
  auto page = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingPage::Sleep);
  if (!page) {
    LOG_ERR("PWR", "OOM: SettingsActivity");
    dismiss();
    return;
  }
  settingsOpen_ = true;
  // Back from 设置 lands on the page that asked, not on this prompt.
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    settingsOpen_ = false;
    finish();
  });
}

void PowerSaverPromptActivity::dismiss() {
  NetworkStartup::saverQuestionDismissed(bobo::time::millis());
  finish();
}

void PowerSaverPromptActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (popup_.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

void PowerSaverPromptActivity::loop() {
  if (settingsOpen_) return;
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  dismiss();  // Back without a choice
}
