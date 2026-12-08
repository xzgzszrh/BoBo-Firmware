#pragma once

#include <memory>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"

// Browses the SD card for a firmware .bin and returns its path as a
// FilePathResult (cancelled when Back is pressed at the root).
class FirmwareFileActivity final : public UiListActivity {
  std::string basepath = "/";
  std::vector<std::string> files;
  std::unique_ptr<char[]> fileNameBuffer;

  // Pull-based rows: the label for the row being laid out lives in this
  // scratch buffer, valid until the next provideRow() call.
  static constexpr size_t ROW_NAME_BUF_SIZE = 512;
  char rowNameBuf[ROW_NAME_BUF_SIZE]{};
  static void provideRow(void* ctx, uint16_t index, freeink::ui::ListItem& item);

  int listCount() const override { return static_cast<int>(files.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleButtons() override;
  void drawChrome() override;
  void drawFooter() override;
  void activateSelected();
  void loadFiles();

 public:
  explicit FirmwareFileActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : UiListActivity("FirmwareFile", renderer, mappedInput) {}
  void onEnter() override;
  void onExit() override;
};
