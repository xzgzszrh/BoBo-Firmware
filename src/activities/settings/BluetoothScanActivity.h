#pragma once

#include <string>

#include "activities/UiListActivity.h"
#include "audio/BluetoothAudio.h"

// 声音与蓝牙 › 添加耳机: asks for pairing mode, runs an inquiry and lists what
// answers, live. A tap connects (the service remembers the headset once it
// connects) and the page closes on success. 重新搜索 runs another inquiry.
class BluetoothScanActivity final : public UiListActivity {
 public:
  explicit BluetoothScanActivity(GfxRenderer& renderer, MappedInputManager& input);
  void onEnter() override;
  void onExit() override;
  void loop() override;

 private:
  static constexpr freeink::ui::ActionId ACTION_RESCAN = ACTION_USER;

  bt::Device devices_[bt::kMaxFound];
  std::string subtitles_[bt::kMaxFound];
  freeink::ui::ListItem items_[bt::kMaxFound]{};
  int count_ = 0;
  uint32_t seenRevision_ = 0;
  char target_[bt::kAddrLen + 1] = {};

  int listCount() const override { return count_; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;
  void refresh();
};
