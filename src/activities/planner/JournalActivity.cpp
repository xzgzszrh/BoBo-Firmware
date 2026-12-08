#include "JournalActivity.h"

#include <I18n.h>
#include <Memory.h>

#include <cstdio>

#include "activities/planner/PlannerTextActivity.h"

JournalActivity::JournalActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : PlannerListActivity("Journal", renderer, mappedInput, tr(STR_APP_JOURNAL), "journal", "journal") {}

const char* JournalActivity::emptyText() const { return tr(STR_JOURNAL_EMPTY); }

void JournalActivity::fill(const JsonVariantConst data) {
  for (JsonVariantConst d : data["days"].as<JsonArrayConst>()) {
    const char* excerpt = d["excerpt"] | "";
    const int entries = d["entries"] | 0;
    char count[48] = {};
    if (entries > 0) snprintf(count, sizeof(count), tr(STR_JOURNAL_ENTRIES_FMT), entries);
    std::string subtitle = excerpt[0] ? excerpt : (entries > 0 ? tr(STR_JOURNAL_NOT_WRITTEN) : "");
    auto& e = rows_.add(d["label"] | "", std::move(subtitle), count);
    e.id = d["day"] | "";
    e.ref = 0;
  }
}

void JournalActivity::open(const PlannerRows::Entry& entry) {
  if (entry.id.empty()) return;
  auto page = makeUniqueNoThrow<PlannerTextActivity>(renderer, mappedInput, entry.label,
                                                     PlannerTextActivity::Kind::JournalDay, "journal?day=" + entry.id);
  if (page) startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}
