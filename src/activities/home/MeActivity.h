#pragma once

#include <memory>

#include "activities/Activity.h"
#include "activities/MainTab.h"
#include "components/MePageUi.h"
#include "util/ButtonNavigator.h"

// The system's 我的 tab: the BoBo account,
// 我的 AI (the voice service and the apps the AI can use), what BoBo keeps for
// the user (胶囊仓, 手账, 记忆), today's capsules, focus and reading, and 设置,
// the one way into the settings tree (SettingsActivity). Every row opens the
// page that owns it; the AI's own settings live on AiSettingsActivity.
// components/MePageUi lays the page out and draws it.
class MeActivity final : public Activity {
 public:
  MeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput) : Activity("Me", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  MainTab mainTab() const override { return MainTab::Me; }
  bool buffersInputDuringRender() const override { return true; }

 private:
  // Snapshot of everything the page shows, and its layout (the theme may have
  // changed while a settings page was open).
  void load();
  void open(int item);
  // A built-in app, opened the way the 应用 tab opens it.
  void openApp(const char* id);
  void openChild(std::unique_ptr<Activity> page);
  meui::Metrics metrics() const;
  meui::Layout layout_{};
  meui::Data data_{};
  int selected_ = meui::kProfile;
  ButtonNavigator navigator_;
};
