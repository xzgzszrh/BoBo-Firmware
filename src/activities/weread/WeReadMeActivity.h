#pragma once

#include <I18n.h>
#include <WeReadStore.h>

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "activities/MainTab.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadSkillClient.h"
#include "util/ButtonNavigator.h"

class WeReadMeActivity final : public Activity {
 public:
  WeReadMeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool statisticsOnly = false);
  ~WeReadMeActivity() override = default;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  WeReadTab wereadTab() const override { return subMenu_ == SubMenu::Main ? WeReadTab::Me : WeReadTab::None; }
  bool buffersInputDuringRender() const override { return true; }
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return syncPending_ || syncActive_; }

 private:
  enum class SubMenu : uint8_t {
    Main,
    ReadingStats,
    ReadingRanking,
    ReadingPreferences,
  };

  enum class MainRow : uint8_t { Account, ReadingStats, ReadingSettings, StorageManager, Sync, Home, Count };
  bool statisticsOnly_ = false;

  void loadAccountState();
  void syncPersonalData();
  WeReadBackground::Job syncJob_ = WeReadBackground::Job::Stats;

  void activateMainRow(int index);

  void renderMain(const Rect& content);
  void renderReadingData(const Rect& content);
  int rankingPage_ = 0;
  int detailsRowY_ = 0;
  int detailsRows_ = 0;

  SubMenu subMenu_ = SubMenu::Main;
  int selectedIndex_ = 0;
  ButtonNavigator buttonNavigator_;

  bool syncPending_ = false;
  bool offlineApproved_ = false;
  bool syncActive_ = false;
  uint32_t workerGeneration_ = 0;
  const char* status_ = nullptr;
  void pollSync();
  WeReadStore::Session session_;
  bool signedIn_ = false;

  WeReadSkill::Stats stats_;
  bool hasStats_ = false;

  // Dynamic layout coordinates for touch hit-testing in Main view
  int profileY_ = 0;
  int profileH_ = 0;
  int gridY_ = 0;
  int cardW_ = 0;
  int cardH_ = 0;
  int menuStartY_ = 0;
  int menuRowH_ = 62;
};
