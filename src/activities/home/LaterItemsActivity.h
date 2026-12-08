#pragma once

#include "activities/planner/PlannerListActivity.h"

// 以后: the undated items (items?view=later, what the old 事项 以后 tab listed),
// opened from the last row of 事项's 日 layer. A row opens the item page.
class LaterItemsActivity final : public PlannerListActivity {
 public:
  LaterItemsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

 private:
  void fill(JsonVariantConst data) override;
  void open(const PlannerRows::Entry& entry) override;
  const char* emptyText() const override;
};
