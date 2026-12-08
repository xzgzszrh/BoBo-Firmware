#include "MemoryActivity.h"

#include <I18n.h>
#include <Memory.h>

#include <cstdio>
#include <cstring>

#include "activities/planner/PlannerTextActivity.h"

namespace {
enum Ref : int { RefFolder = 0, RefNote = 1, RefOverview = 2 };

// "#a #b" for a folder's tags, leaving out the one that only repeats its name.
std::string tagLine(JsonArrayConst tags, const char* name = "") {
  std::string out;
  for (const char* tag : tags) {
    if (!tag || !tag[0] || !strcmp(tag, name)) continue;
    if (!out.empty()) out += " ";
    out += "#";
    out += tag;
  }
  return out;
}
}  // namespace

MemoryActivity::MemoryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string folderId,
                               std::string title)
    : PlannerListActivity("Memory", renderer, mappedInput, title.empty() ? tr(STR_APP_MEMORY) : title,
                          folderId.empty() ? "memory" : "memory?folder=" + folderId,
                          folderId.empty() ? "memory" : std::string()),
      folderId_(std::move(folderId)) {}

const char* MemoryActivity::emptyText() const { return tr(STR_MEMORY_EMPTY); }

void MemoryActivity::fill(const JsonVariantConst data) {
  char count[32];
  if (folderId_.empty()) {
    for (JsonVariantConst r : data["recent"].as<JsonArrayConst>()) {
      auto& e = rows_.add(r["title"] | "", std::string(r["folder"] | "") + " · " + (r["excerpt"] | ""));
      e.heading = tr(STR_MEMORY_RECENT);
      e.id = r["id"] | "";
      e.ref = RefNote;
    }
    for (JsonVariantConst f : data["folders"].as<JsonArrayConst>()) {
      const int depth = f["depth"] | 0;
      snprintf(count, sizeof(count), tr(STR_MEMORY_FILES_FMT), f["files"] | 0);
      std::string name = std::string(static_cast<size_t>(depth) * 2, ' ') + (f["name"] | "");
      auto& e = rows_.add(std::move(name), tagLine(f["tags"].as<JsonArrayConst>(), f["name"] | ""), count);
      e.heading = tr(STR_MEMORY_FOLDERS);
      e.id = f["id"] | "";
      e.ref = RefFolder;
    }
    return;
  }
  JsonVariantConst overview = data["overview"];
  if (overview.is<JsonObjectConst>()) {
    auto& e = rows_.add(overview["title"] | tr(STR_MEMORY_OVERVIEW), overview["text"] | "");
    e.heading = tr(STR_MEMORY_OVERVIEW);
    e.id = overview["id"] | "";
    e.ref = RefOverview;
  }
  for (JsonVariantConst n : data["notes"].as<JsonArrayConst>()) {
    auto& e = rows_.add(n["title"] | "", n["excerpt"] | "", (n["pinned"] | false) ? tr(STR_MEMORY_PINNED) : "");
    e.heading = tagLine(data["folder"]["tags"].as<JsonArrayConst>());
    if (e.heading.empty()) e.heading = tr(STR_MEMORY_NOTES);
    e.id = n["id"] | "";
    e.ref = RefNote;
  }
  for (JsonVariantConst c : data["children"].as<JsonArrayConst>()) {
    snprintf(count, sizeof(count), tr(STR_MEMORY_FILES_FMT), c["files"] | 0);
    auto& e = rows_.add(c["name"] | "", {}, count);
    e.heading = tr(STR_MEMORY_FOLDERS);
    e.id = c["id"] | "";
    e.ref = RefFolder;
  }
}

void MemoryActivity::open(const PlannerRows::Entry& entry) {
  if (entry.id.empty()) return;
  std::unique_ptr<Activity> page;
  if (entry.ref == RefFolder) {
    std::string name = entry.label;
    name.erase(0, name.find_first_not_of(' '));
    page = makeUniqueNoThrow<MemoryActivity>(renderer, mappedInput, entry.id, name);
  } else {
    page = makeUniqueNoThrow<PlannerTextActivity>(renderer, mappedInput, entry.label,
                                                  PlannerTextActivity::Kind::MemoryFile, "memory?file=" + entry.id);
  }
  if (page) startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}
