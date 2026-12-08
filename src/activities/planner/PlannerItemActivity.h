#pragma once

#include <string>

#include "activities/UiListActivity.h"
#include "activities/planner/PlannerFeed.h"

// One task or event from BoBo 规划: its title, time and notes, its small steps
// (tap to tick) and what to do with it now (done, start, today, tomorrow,
// later, let go). The result is not cancelled when anything changed.
class PlannerItemActivity final : public UiListActivity {
 public:
  PlannerItemActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string id)
      : UiListActivity("PlannerItem", renderer, mappedInput), id_(std::move(id)) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  // A capsule recording on an item's page adds to that item's conversation with BoBo (X-Capture-Ref = its id).
  const char* capsuleRef() const override { return id_.c_str(); }
  const char* capsuleTitle() const override { return title_.c_str(); }

 private:
  int listCount() const override { return rows_.count(); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override;

  void rebuild();
  void run(const char* op, int index = -1);

  std::string id_;
  std::string title_;  // the item's, once known (capsuleTitle)
  PlannerFeed feed_;
  PlannerRows rows_;
  bool changed_ = false;
};
