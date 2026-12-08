#pragma once

#include <FreeInkApp.h>

#include <string>
#include <vector>

#include "planner/Planner.h"

class GfxRenderer;

// The data side of a BoBo 规划 list screen: one GET at a time (its SD cache,
// when it has one, shows first). Changes go through planner::act. Admission can
// retry in poll(); the shared worker, not this page, owns temporary Wi-Fi.
class PlannerFeed {
 public:
  enum class State : uint8_t { Idle, Loading, Ready, Failed };

  // Shows the cache (when named and present) and starts the request.
  void load(std::string path, const char* cacheName = nullptr);
  // Every loop pass: true once when the GET finished (ok or not).
  bool poll();
  bool busy() const { return pendingLoad_ || job_; }
  void release(GfxRenderer& renderer);

  JsonVariantConst data() const { return doc_.as<JsonVariantConst>(); }
  bool hasData() const { return hasData_; }
  State state() const { return state_; }
  const std::string& error() const { return error_; }
  const std::string& path() const { return path_; }

 private:
  void tryLoad();

  planner::JobPtr job_;
  JsonDocument doc_{psramJson()};
  std::string path_, cacheName_, error_;
  State state_ = State::Idle;
  bool hasData_ = false;
  bool pendingLoad_ = false;
  uint32_t lastAttempt_ = 0;
};

// Rows for a FreeInkUI list: entry strings plus the ListItems pointing at them.
struct PlannerRows {
  struct Entry {
    std::string label, subtitle, value, heading, id;
    int ref = -1;
    bool toggle = false, checked = false;
  };
  std::vector<Entry> entries;
  std::vector<freeink::ui::ListItem> items;

  void clear() {
    entries.clear();
    items.clear();
  }
  Entry& add(std::string label, std::string subtitle = {}, std::string value = {});
  // Points the ListItems at the entries; call after the last add().
  void bind();
  int count() const { return static_cast<int>(items.size()); }
};
