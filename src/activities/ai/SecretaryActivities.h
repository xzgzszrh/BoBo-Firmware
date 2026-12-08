#pragma once

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "agent/Secretary.h"

// A2-2: the device pages of "BoBo asks, you answer" (agent/Secretary.h). Placeholder
// visuals in the existing list style; final page designs are still to come.
// Both read only the local planner table, the local replies and the cached threads;
// the network is used only by the explicit refresh rows.

// One item's conversation: the cached thread, the local reply (待发送 / not taken),
// and, when BoBo's question is open, its choices and 写回复…. A capsule recording
// started here (长按胶囊键) adds to this item (capsuleRef()).
class SecretaryThreadActivity final : public UiListActivity {
 public:
  SecretaryThreadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string itemId, std::string title);
  // From Today's question (planner::Ask): `seed` holds BoBo's question as the thread's
  // last message (turn = me), shown and answerable until the cached thread has it.
  SecretaryThreadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string itemId, std::string title,
                          agent::secretary::Thread seed);
  void onEnter() override;
  void loop() override;
  const char* capsuleRef() const override { return itemId_.c_str(); }
  const char* capsuleTitle() const override { return title_.c_str(); }

 private:
  enum class Action { Info, Choice, Write, Dismiss, Refresh };
  struct Row {
    Action action;
    std::string label, subtitle, value;
    const char* heading;
    int arg;
    bool enabled = true;
  };
  void rebuildRows();
  void answer(const std::string& choice, const std::string& text);
  int listCount() const override { return static_cast<int>(items_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override { return title_.c_str(); }

  const std::string itemId_;
  std::string title_;
  agent::secretary::Thread seed_;
  agent::secretary::Thread thread_;
  agent::secretary::Reply local_;
  bool hasLocal_ = false;
  uint64_t question_ = 0;
  std::string notice_;
  uint32_t shownRevision_ = 0;
  uint32_t shownScans_ = 0;         // voice::capsule::scans() at the last rebuild
  uint64_t focusedQuestion_ = 0;    // the question the button-board cursor was put on
  bool shownRefreshing_ = false;
  std::vector<Row> rows_;
  std::vector<freeink::ui::ListItem> items_;
};

// 待你回复: the local table's turn = me items, each opening its conversation.
class SecretaryInboxActivity final : public UiListActivity {
 public:
  SecretaryInboxActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void loop() override;

 private:
  struct Row {
    std::string id, label, subtitle;
    bool sync = false;  // the explicit "sync the tasks" row
  };
  void rebuildRows();
  int listCount() const override { return static_cast<int>(items_.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;

  uint32_t shownRevision_ = 0, shownTable_ = 0;
  std::vector<Row> rows_;
  std::vector<freeink::ui::ListItem> items_;
};
