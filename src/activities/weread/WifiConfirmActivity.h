#pragma once

#include "activities/Activity.h"
#include "components/OptionPopup.h"

// Confirmation dialog shown in offline mode when a network action is triggered.
// Options:
//   0: "连接" (temporary connection, disconnected after task)
//   1: "开启在线模式" (permanently switch to online mode & connect)
//   2: "取消" (abort task)
class WifiConfirmActivity final : public Activity {
 private:
  OptionPopup confirmPopup;

 public:
  WifiConfirmActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~WifiConfirmActivity() override = default;

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;
};
