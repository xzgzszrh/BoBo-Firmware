#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "activities/planner/PlannerFeed.h"

// A long BoBo 规划 text in pages: a day of 手账 (BoBo's diary, the day's
// timeline and the user's note) or one 记忆 note. Either the text is given, or
// it is fetched from `path` and composed by `kind`.
class PlannerTextActivity final : public Activity {
 public:
  enum class Kind : uint8_t { Plain, JournalDay, MemoryFile };

  PlannerTextActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title, std::string text)
      : Activity("PlannerText", renderer, mappedInput), title_(std::move(title)), text_(std::move(text)) {}
  PlannerTextActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title, Kind kind,
                      std::string path)
      : Activity("PlannerText", renderer, mappedInput), title_(std::move(title)), kind_(kind), path_(std::move(path)) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool buffersInputDuringRender() const override { return true; }
  bool canBatchBufferedInput() const override { return true; }
  // A 胶囊仓 capsule shown as plain text (units without a camera): a capsule recording here adds to it.
  void setCapsuleRef(std::string ref, std::string title) {
    capsuleRef_ = std::move(ref);
    capsuleTitle_ = std::move(title);
  }
  const char* capsuleRef() const override { return capsuleRef_.empty() ? nullptr : capsuleRef_.c_str(); }
  const char* capsuleTitle() const override { return capsuleTitle_.c_str(); }

 private:
  void compose();

  std::string title_, text_, capsuleRef_, capsuleTitle_;
  Kind kind_ = Kind::Plain;
  std::string path_;
  PlannerFeed feed_;
  std::vector<std::string> lines_;
  int page_ = 0, rows_ = 1, width_ = 0;
};
