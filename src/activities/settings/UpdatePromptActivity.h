#pragma once

#include <atomic>
#include <string>

#include "activities/Activity.h"
#include "components/UpdateNotesView.h"
#include "util/ButtonNavigator.h"

// 发现新版本弹窗：后台上报得知有新版本后，在首页 / 主标签页上弹出（不打断阅读）。
// 立即更新 → 系统更新页直达更新详情；稍后 → 本次开机不再提示；跳过此版本 → 记住构建号。
class UpdatePromptActivity final : public Activity {
 public:
  UpdatePromptActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string version, int build);

  // Main-loop hook: pushes the prompt when the background check-in reported a
  // newer build, auto-check is on, the build is not skipped, it has not been
  // shown this boot, and the current screen is a top-level one (never over the
  // reader, the update page or any task in progress). Cheap when idle.
  static void tick(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return fetchPending; }

 private:
  enum Action : int { ACTION_UPDATE = 0, ACTION_LATER = 1, ACTION_SKIP = 2, ACTION_COUNT = 3 };

  std::string version;
  int build = 0;
  std::string title;
  UpdateNotesView notes;
  bool fetchPending = true;
  bool fetching = true;  // drawn as "loading release notes" until the fetch returns
  std::atomic<int> selected{ACTION_UPDATE};
  ButtonNavigator buttonNavigator;

  void fetchNotes();
  void activate(int action);

  struct Layout {
    Rect body;
    Rect buttons[ACTION_COUNT];
  };
  Layout layout() const;
};
