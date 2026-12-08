#pragma once

#include "activities/Activity.h"
#include "components/OptionPopup.h"

class WeReadReadingTimeConsentActivity final : public Activity {
 public:
  WeReadReadingTimeConsentActivity(GfxRenderer& renderer, MappedInputManager& input)
      : Activity("WeReadReadingTimeConsent", renderer, input) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  OptionPopup popup;
};
