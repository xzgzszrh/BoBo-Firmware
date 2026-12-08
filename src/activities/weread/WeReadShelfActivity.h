#pragma once

#include <bobo/storage.h>
#include <I18n.h>
#include <WeReadStore.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "activities/MainTab.h"
#include "activities/weread/WeReadJobRunner.h"
#include "activities/weread/WeReadShelfSource.h"
#include "reading/ShelfGridView.h"
#include "util/ButtonNavigator.h"

// 微信读书's 书架 tab: the shared cover grid (reading::ShelfGridView) over the
// account's shelf (WeReadShelfSource), in the app's own chrome: search field,
// 书架 heading with 同步 / 选择, the 发现 / 书架 / 我 tab bar, and 选择's
// download / delete bar.
class WeReadShelfActivity final : public Activity {
 public:
  WeReadShelfActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~WeReadShelfActivity() override = default;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  WeReadTab wereadTab() const override { return WeReadTab::Shelf; }
  bool buffersInputDuringRender() const override { return true; }
  void render(RenderLock&&) override;
  void requestUpdate(bool immediate = false) override;
  bool preventAutoSleep() override;

  static void markDirty();
  // Drops the book list and covers kept for the next visit (app closing).
  static void releaseRetained();

 private:
  void loadShelf();
  // The book's page (a long press).
  void openBook(size_t index);
  // A tap: the reader, through the book's page when it was never opened here.
  void readBook(size_t index);
  void showChild(std::unique_ptr<Activity> screen);

  // 选择: covers toggle a selection; the bottom bar downloads the selected
  // books or deletes their downloads.
  bool selecting_ = false;
  std::vector<std::string> selectedIds_;
  Rect selectAction_{}, selectAllAction_{}, cancelAction_{}, downloadAction_{}, deleteAction_{};
  uint32_t downloadsRevision_ = 0;
  bool isSelected(const std::string& id) const;
  void toggleSelected(const std::string& id);
  void setSelecting(bool on);
  void downloadSelected(bool networkApproved = false);
  void deleteSelected();
  void drawSelectBar(int pages);
  bool handleSelectTap(int x, int y);
  void startSync(bool networkApproved = false);
  // Stops a running sync / Wi-Fi wait and drops an offline-mode connection.
  void cancelSync();
  // A completed sync: release the network and reload the shelf it wrote.
  void finishSync();
  void turnPage(int delta);
  void openSearch();
  void prepareVisibleBooks();
  void updateLayout();

  WeReadShelfSource source_;
  reading::ShelfGridView view_;
  WeReadJobRunner runner_;
  ButtonNavigator buttonNavigator_;

  Rect syncAction_{};  // 同步 beside the 书架 heading

  bool isSyncing_ = false;
  std::string statusMessage_;

  enum class SyncPhase : uint8_t { None, Runner, BookExtras };
  SyncPhase syncPhase_ = SyncPhase::None;
  std::vector<std::string> booksNeedingExtra_;  // ids for the one ShelfExtras request
  bool extraActive_ = false;
  bool offlineApproved_ = false;
  uint32_t extraGeneration_ = 0;

  // Wi-Fi connection tracking
  bool waitingForWifi_ = false;
  unsigned long wifiConnectStartTime_ = 0;
  std::string connectingSsid_;
};
