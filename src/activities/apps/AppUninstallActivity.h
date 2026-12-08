#pragma once

#include <I18n.h>

#include "activities/util/ConfirmationActivity.h"
#include "apps/AppRegistry.h"

class AppUninstallActivity final : public ConfirmationActivity {
 public:
  AppUninstallActivity(GfxRenderer& renderer, MappedInputManager& input, const std::string& id, const char* label)
      : ConfirmationActivity(renderer, input, tr(STR_APP_UNINSTALL), apps::uninstallPrompt(id, label)), id_(id) {}

 protected:
  const char* onConfirm() override {
    RenderLock stateLock;
    return apps::registry().uninstall(id_) ? nullptr : tr(STR_APP_UNINSTALL_INCOMPLETE);
  }

 private:
  std::string id_;
};
