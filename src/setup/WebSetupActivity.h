#pragma once
#include "activities/Activity.h"
class WebSetupActivity final : public Activity {
 public:
  WebSetupActivity(GfxRenderer& renderer, MappedInputManager& input) : Activity("BoBoSetup", renderer, input) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }
  bool handleHomeGesture() override { return true; }

 private:
  char qr_[256] = {};
  bool verifying_ = false;
};
