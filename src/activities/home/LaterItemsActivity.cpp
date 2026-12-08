#include "LaterItemsActivity.h"

#include <I18n.h>
#include <Memory.h>

#include <string>

#include "activities/planner/PlannerItemActivity.h"

LaterItemsActivity::LaterItemsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : PlannerListActivity("LaterItems", renderer, mappedInput, tr(STR_TASKS_LATER), "items?view=later", "items-later") {
}

const char* LaterItemsActivity::emptyText() const { return tr(STR_TASKS_EMPTY); }

void LaterItemsActivity::fill(const JsonVariantConst data) {
  // As the old 以后 tab: the deadline note and next small step under the title,
  // steps done on the right.
  for (JsonVariantConst section : data["sections"].as<JsonArrayConst>()) {
    const char* heading = section["title"] | "";
    for (JsonVariantConst r : section["rows"].as<JsonArrayConst>()) {
      planner::Row row;
      planner::parseRow(r, row);
      std::string subtitle = row.when;
      if (!row.step.empty() && !row.done()) subtitle += (subtitle.empty() ? "" : " · ") + row.step;
      std::string value;
      if (row.stepsTotal > 0) value = std::to_string(row.stepsDone) + "/" + std::to_string(row.stepsTotal);
      auto& e = rows_.add(row.title, std::move(subtitle), std::move(value));
      e.heading = heading;
      e.id = row.id;
      e.ref = 0;
    }
  }
}

void LaterItemsActivity::open(const PlannerRows::Entry& entry) {
  if (entry.id.empty()) return;
  auto page = makeUniqueNoThrow<PlannerItemActivity>(renderer, mappedInput, entry.id);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult& result) {
    if (!result.isCancelled) reload();
    requestUpdate();
  });
}
