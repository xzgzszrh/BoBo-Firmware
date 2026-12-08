#pragma once
#include <array>
#include <string>

#include "activities/UiListActivity.h"

class WeReadSyncStatusActivity final : public UiListActivity {
 public:
  WeReadSyncStatusActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("ReadingSyncStatus", renderer, input) {}
  void onEnter() override;
  void onExit() override;
  bool preventAutoSleep() override { return working_; }

 private:
  std::array<freeink::ui::ListItem, 4> rows_{};
  std::array<std::string, 4> values_;
  bool working_ = false;
  uint32_t generation_ = 0;
  int listCount() const override { return rows_.size(); }
  const char* headerTitle() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  void synchronize(bool approved = false);
};
