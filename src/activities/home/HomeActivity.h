#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/TodayHomeUi.h"
#include "planner/Planner.h"
#include "util/ButtonNavigator.h"

// Kept out of this header: the sleep screen includes it next to PNGdec, whose
// zlib `local` macro breaks the FreeInkUI headers OptionPopup pulls in.
class OptionPopup;

// 最近阅读, the Today page (see components/TodayHomeUi.h). The overview is
// drawn from its SD cache at once and refreshed in the background; actions
// (done, start / put down, reminder cards) post
// to the cloud and refresh it. Long-press on the focus slot picks its mode; a
// horizontal swipe across it (Left / Right on button boards, with the cursor on
// it) pages its carousel of recent things. Long-press on the lower half picks
// its module (schedule, recent apps, recent books, 番茄钟).
// BoBo's proposals are answered in 事项 only: a tap on one here opens 事项.
// While the page is up, the clock bands (status strip, focus timer, the time
// grid) repaint on their own with a partial refresh.
class HomeActivity final : public Activity {
 public:
  // Out of line, where OptionPopup is complete.
  explicit HomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool cleanInitialRefresh = false);
  ~HomeActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  MainTab mainTab() const override { return MainTab::Recent; }
  bool buffersInputDuringRender() const override { return true; }
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }
  // Every ordinary update redraws the whole page; only the clock ticks patch bands.
  void requestUpdate(bool immediate = false) override {
    fullPending_.store(true);
    Activity::requestUpdate(immediate);
  }

  // Fills `books` with the book being read and the next ones on the shelf
  // (shared with the sleep screen, which draws this page from the caches).
  static void loadBooks(std::vector<HomeBook>& books);
  // The carousel page outlives the page's instances (every tab switch builds a
  // new one); a sleep starts it over at the resolved focus.
  static void resetCarousel();

 private:
  enum class JobKind : uint8_t { None, Refresh, Action };

  // userRequest: the user asked for it (sync status, 重试), which resumes paused Wi-Fi joins.
  void refresh(bool startWifi, bool userRequest = false);
  // Posts a reminder card's answer; false when another one is still saving.
  bool actBody(const std::string& path, const std::string& body);
  bool canAct() const;
  void pumpJob();
  void tick();
  void handleHit(const TodayHomeUi::Hit& hit);
  void openBook(int index);
  void openItem(const std::string& id);
  // A2-2: the item's conversation with BoBo (its question on Today, a row waiting for the user).
  void openThread(const std::string& id);
  // 待你回复: every item BoBo waits on the user for (the Today ask rows' count pill).
  void openAskInbox();
  void openApp(const char* id);
  void openFocusPicker();
  // Button boards: the six keys open the six zones (TodayHomeUi::drawButtonHome).
  void handleButtonHome();
  void openLowerPicker();
  void stepCarousel(int direction);
  bool pickerOpen() const;
  void buildPendingCover();
  void buildLocalCover();
  bool stale(uint32_t maxAgeSeconds) const;

  std::unique_ptr<TodayHomeUi> ui_;
  // The focus-slot mode picker, or a delivered brief's text.
  std::unique_ptr<OptionPopup> popup_;
  ButtonNavigator buttonNavigator;
  int selected_ = 0;
  bool firstRenderDone = false;
  bool weReadBooksVisible_ = false;
  const bool cleanInitialRefresh;
  planner::JobPtr job_;
  JobKind jobKind_ = JobKind::None;
  bool refreshPending_ = false;
  uint32_t lastAdmission_ = 0;
  TodayHomeUi::PendingCover pendingCover_;
  std::vector<std::string> failedCovers_;
  // A local EPUB's Home-size thumbnail being built on WeReadBackground (buildLocalCover).
  bool localCoverActive_ = false;
  uint32_t localCoverGeneration_ = 0;
  std::string localCoverPath_;
  // Clock bands due for a partial repaint (TodayHomeUi::Band), and whether a
  // whole-page update is pending; set on the loop task, taken by render().
  std::atomic<uint8_t> tickBands_{0};
  std::atomic<bool> fullPending_{true};
  uint32_t loanCount_ = 0;
  uint32_t engineRevision_ = 0, recentRevision_ = 0;
  // pomodoro::generation() the page last drew.
  uint32_t pomoGen_ = 0;
};
