#pragma once

#include <memory>
#include <string>
#include <vector>

#include "FontDetailActivity.h"
#include "FontInstaller.h"
#include <bobo/net.h>
#include "activities/UiTabListActivity.h"
#include "fonts/FontCatalog.h"

// The cloud font library: one list of families with 推荐 / 全部 / 中文 / 西文
// filter tabs (empty filters hidden; 推荐 in the manifest's recommended order)
// under a one-line guide. A row opens FontDetailActivity (info, preview, 下载并使用
// / 使用 / 更新 / 删除); choosing a font there returns straight to whoever opened
// the library (the reader's 字体 sheet, the text settings, the guide's prompt).
// Wi-Fi is reused when already up. The manifest is v2 (sha256, coverage,
// licence, recommendations), else v1 (FontCatalog).
class FontDownloadActivity final : public UiTabListActivity {
 public:
  // openRecommended: start on 推荐 (the first-online prompt, the guide).
  explicit FontDownloadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool openRecommended = false);

  void onEnter() override;
  void onExit() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state_ == LOADING; }
  // The catalog loads on a worker (FontCatalog::startFetch); the loop only polls it, so it needs no busy pass
  // (the worker's Transfer keeps the CPU at full speed) except to start it.
  bool skipLoopDelay() override { return loadPending_; }

 private:
  enum State : uint8_t { WIFI, LOADING, LIST, FAILED };
  enum Filter : uint8_t { FILTER_RECOMMENDED, FILTER_ALL, FILTER_CJK, FILTER_LATIN, FILTER_COUNT };

  State state_ = WIFI;
  const bool openRecommended_;
  FontInstaller fontInstaller_;
  // This screen brought Wi-Fi up, so it tears it down again on exit.
  bool ownsWifi_ = false;
  bobo::net::Lease wifi_{false};  // Wi-Fi stays up while the library is open
  bool loadPending_ = false;
  // The running manifest fetch (FontCatalog::startFetch ticket), 0 when none. Back cancels it.
  uint32_t listTicket_ = 0;
  // A detail page selected a font: leave to the caller on the next loop pass.
  bool finishPending_ = false;
  std::string errorText_;
  FontDetailOutcome detailOutcome_;

  FontCatalog catalog_;

  // Visible filter tabs (non-empty ones) and the active one.
  Filter tabs_[FILTER_COUNT] = {FILTER_ALL, FILTER_CJK, FILTER_LATIN, FILTER_RECOMMENDED};
  int tabCount_ = 1;
  int tab_ = 0;
  // Family indices of the active filter, rebuilt on a filter change.
  std::vector<int> filtered_;

  // Row cache for the active filter: rebuilt only when the visible list
  // changes, never for cursor movement or tap flash repaints.
  std::vector<std::string> rowSubtitles_;
  std::vector<freeink::ui::ListItem> rowItems_;
  bool rowsDirty_ = true;
  void rebuildRows();

  // --- UiTabListActivity contract ---
  int listCount() const override;
  int tabCount() const override { return tabCount_; }
  int activeTab() const override { return tab_; }
  const char* tabLabel(int index) const override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleButtons() override;
  bool handleCustomInput() override;
  void drawChrome() override;
  void drawFooter() override;

  void startWifi();
  void startManifest();
  void pollManifest();
  void cancelManifest(uint32_t waitMs);
  void applyFilter(int tab, bool resetSelection);
  void setupTabs();
  void openDetail(int familyIndex);
  void onDetailClosed();
  static std::string formatSize(uint32_t bytes);
};
