#pragma once

#include "activities/planner/PlannerListActivity.h"

// 手账 (built-in app): the days with something in them, newest first, each with
// the opening of BoBo's third-person diary; a day opens its diary, the day's
// timeline and the user's note.
class JournalActivity final : public PlannerListActivity {
 public:
  JournalActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 private:
  void fill(JsonVariantConst data) override;
  void open(const PlannerRows::Entry& entry) override;
  const char* emptyText() const override;
};
