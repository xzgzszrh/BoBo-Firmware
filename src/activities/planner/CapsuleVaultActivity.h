#pragma once

#include "activities/planner/PlannerListActivity.h"

// 胶囊仓 (built-in app): the thoughts dropped in from the website, the voice
// assistant or MCP, newest first, each with what BoBo made of it (a task, a
// memory, a journal line) or that it is still waiting to be sorted. On camera
// units a capsule opens CapsuleDetailActivity (补一张照片).
class CapsuleVaultActivity final : public PlannerListActivity {
 public:
  CapsuleVaultActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void loop() override;

 private:
  void fill(JsonVariantConst data) override;
  void open(const PlannerRows::Entry& entry) override;
  const char* emptyText() const override;

  // Voice captures still on the card (voice::capsule), shown above the list.
  int shownPending_ = 0;
  // Capsule photos still on the card (camera units).
  int shownPhotos_ = 0;
};
