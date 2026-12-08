#pragma once

#include "activities/Activity.h"
#include "components/OptionPopup.h"

class GfxRenderer;
class MappedInputManager;

// 您已开启超省电模式: shown over the page whose network request 超省电模式 refused
// (NetworkStartup, saver::Permit), and when the Wi-Fi picker opens with it on.
//   临时允许 - the network works again until the device next locks or sleeps (background
//              sync and 一直连接 stay off); pages still holding a lease join at once, a page
//              that already gave up joins on its retry.
//   去设置   - 设置 › 显示与锁屏 (the 超省电模式 switch); Back returns to the page.
//   取消     - nothing changes; the question stays quiet for a minute (saver::kQuietMs).
class PowerSaverPromptActivity final : public Activity {
 public:
  PowerSaverPromptActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  // Main loop, every pass: asks once per refused user request, over whatever page is in front.
  static void tick(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool allowsArcMenu() const override { return false; }

 private:
  void openSettings();
  void dismiss();

  OptionPopup popup_;
  bool settingsOpen_ = false;
};
