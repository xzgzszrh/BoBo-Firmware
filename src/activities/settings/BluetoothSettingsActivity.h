#pragma once

#include <string>
#include <vector>

#include "SettingsActivity.h"
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

// 设置 › 声音与蓝牙: the remembered headsets (tap connects or disconnects, a
// long-press offers 忘记此耳机), 添加耳机 (BluetoothScanActivity), the speaker
// mode (BluetoothSpeakerActivity), the two headset switches and the volume.
// Rows follow the Bluetooth service live (audio/BluetoothAudio.h).
class BluetoothSettingsActivity final : public UiListActivity {
 public:
  explicit BluetoothSettingsActivity(GfxRenderer& renderer, MappedInputManager& input);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  enum class Kind : uint8_t { Headset, Add, Speaker, Setting, Volume };
  struct Row {
    Kind kind;
    int index;  // headset slot or settings_ index
  };

  std::vector<Row> rows_;
  std::vector<SettingInfo> settings_;
  std::vector<std::string> labels_;
  std::vector<std::string> subtitles_;
  std::vector<freeink::ui::ListItem> items_;
  OptionPopup popup_;
  uint32_t seenRevision_ = 0;

  void rebuildRows();
  int listCount() const override { return static_cast<int>(rows_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
  bool handleCustomInput() override;
  const char* headerTitle() const override;
  void toggleHeadset(int slot);
  void openVolume();
};
