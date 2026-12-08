#pragma once

#include "activities/planner/PlannerListActivity.h"

// 记忆 (built-in app), read-only: the topic folders (关于我 first) with the
// recently updated notes; a folder lists its overview, notes and sub-folders,
// a note opens in full. Editing stays on the BoBo website and with BoBo.
class MemoryActivity final : public PlannerListActivity {
 public:
  // folderId empty: the folder list; else that folder.
  MemoryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string folderId = {},
                 std::string title = {});

 private:
  void fill(JsonVariantConst data) override;
  void open(const PlannerRows::Entry& entry) override;
  const char* emptyText() const override;

  std::string folderId_;
};
