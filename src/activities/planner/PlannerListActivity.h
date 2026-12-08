#pragma once

#include <string>

#include "activities/UiListActivity.h"
#include "activities/planner/PlannerFeed.h"

// Base of the built-in BoBo 规划 apps (手账, 记忆, 胶囊仓): a list loaded from
// one planner path, its SD cache shown first, with the loading / offline /
// empty states as a single message row (tap to retry).
class PlannerListActivity : public UiListActivity {
 public:
  void onEnter() override;
  void onExit() override;
  void loop() override;

 protected:
  PlannerListActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title,
                      std::string path, std::string cacheName = {})
      : UiListActivity(name, renderer, mappedInput),
        title_(std::move(title)),
        path_(std::move(path)),
        cacheName_(std::move(cacheName)) {}

  // Fill rows_ from the response (entries only; the base binds them).
  virtual void fill(JsonVariantConst data) = 0;
  // A row of the subclass (refs >= 0) was activated.
  virtual void open(const PlannerRows::Entry& entry) = 0;
  virtual const char* emptyText() const = 0;

  void reload();
  void rebuild();

  PlannerFeed feed_;
  PlannerRows rows_;
  std::string title_;

 private:
  int listCount() const override { return rows_.count(); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override { return title_.c_str(); }

  std::string path_, cacheName_;
};
