#pragma once

#include <atomic>

#include "activities/Activity.h"
#include "components/UpdateNotesView.h"
#include "util/ButtonNavigator.h"

// 系统已更新: the first start of this firmware removed the apps installed
// before (util/DataDirMigration.h); this page lists them once, over Home or a
// main tab, with 打开应用商店 and 知道了. Either button, or Back, dismisses it
// for good; a page left open by sleep comes back at the next start.
class AppsReinstallNoticeActivity final : public Activity {
 public:
  AppsReinstallNoticeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  // Main loop: pushes the page when the notice waits and the screen in front is
  // a top-level one (never over the reader or a task in progress). No SD access.
  static void tick(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Action : int { ACTION_STORE = 0, ACTION_DISMISS = 1, ACTION_COUNT = 2 };

  UpdateNotesView list;  // the removed apps, paged
  std::atomic<int> selected{ACTION_STORE};
  ButtonNavigator buttonNavigator;

  void activate(int action);

  struct Layout {
    int headlineY = 0;
    Rect body;
    Rect buttons[ACTION_COUNT];
  };
  Layout layout() const;
};
