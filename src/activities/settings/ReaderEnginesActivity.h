#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "apps/AppEngines.h"

// 设置 › 阅读 › 阅读引擎 (API 8): one row per book
// format an installed reading engine declares, showing who opens it (系统 or the engine); a tap
// picks among 系统 and the engines for that format. Without engines: a line saying how to get one.
class ReaderEnginesActivity final : public UiListActivity {
 public:
  ReaderEnginesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;

 private:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

  bool handleCustomInput() override;
  uint32_t revision_ = 0;
  void load();
  void choose(size_t row);

  static constexpr int kMaxRows = 12;
  std::vector<apps::engines::Candidate> engines_;
  std::vector<std::string> formats_;
  std::string rowLabels_[kMaxRows];
  std::string rowValues_[kMaxRows];
  freeink::ui::ListItem rowItems_[kMaxRows]{};
};
