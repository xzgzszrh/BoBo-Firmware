#pragma once

#include "activities/Activity.h"
#include "components/UiAppHost.h"

// 蓝牙音箱: the module in mode 3, the device a Bluetooth speaker for a phone.
// A large speaker, how to connect from the phone, the connection state as far
// as the module reports it, 播放 / 暂停 (AT+PP) and 退出 (back to mode 1).
// Keeps the device awake; leaves by itself after 10 minutes without a phone,
// or when something else took the module (a voice chat).
class BluetoothSpeakerActivity final : public Activity, private UiAppHost {
 public:
  explicit BluetoothSpeakerActivity(GfxRenderer& renderer, MappedInputManager& input);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;

 private:
  static constexpr freeink::ui::ActionId ACTION_PLAY = 1;
  static constexpr freeink::ui::ActionId ACTION_EXIT = 2;

  uint32_t seenRevision_ = 0;
  uint32_t idleSince_ = 0;  // no phone connected since
  bool established_ = false;  // the module reached mode 3

  static void sceneScreen(UiScreen& screen, void* user);
  void buildScene(UiScreen& screen);
  void leave();
};
