#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "BoBoFlatUi.h"
#include "BoBoLibraryUi.h"
#include "BoBoReadHome.h"
#include "BoBoSearchUi.h"
#include "VisibleBookCovers.h"
#include "activities/Activity.h"
#include "apps/AppEngines.h"
#include "reading/LocalShelfSource.h"
#include "reading/ShelfGridView.h"
#include "util/PsramString.h"

// Local library shell. Returning from the reader restores the originating tab;
// the Home paint and input use the same bounded set of actual book slots.
// Drawing of 主页, 书库 and 搜索 lives in BoBoHomeUi / BoBoLibraryUi /
// BoBoSearchUi (snapshots in, tap targets out); this class owns the data, the
// input and the navigation.
//
// 2.5.5 (the Apple Books layout): three tabs in a
// floating capsule, 主页 / 书库 / 搜索. 浏览 (the card's folders) is a page
// pushed over 搜索, 设置 one pushed over 主页 (its round button); both carry a
// back button. E-ink: a FAST refresh per input, a HALF one on a tab change, on
// coming back from the reader and after every eighth FAST one.
class BoBoReadActivity final : public Activity {
 public:
  // Browse and Settings are pushed pages (their tab-bar slot is 搜索 / 主页);
  // the enum order is the serial / s_memory order: append only.
  enum class Tab : uint8_t { Home, Library, Browse, Settings, Search };
  static constexpr int kTabCount = 3;  // the tab bar's slots: 主页, 书库, 搜索
  static constexpr int kFastPerHalf = 16;

  BoBoReadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~BoBoReadActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  void requestUpdate(bool immediate = false) override;
  bool buffersInputDuringRender() const override { return true; }
  // 之前读过 pages with a right swipe: only a swipe from the very edge is Back.
  float backEdgeFraction() const override { return 0.08f; }

  // What the next BoBo阅读 screen opens on (serial commands, links).
  static void openOn(Tab tab, const std::string& browseDir = {});
  // The next BoBo阅读 screen opens this book's detail page on top.
  static void openDetailOnEnter(const std::string& path);

 private:
  struct Row {
    enum class Kind : uint8_t { Section, Entry, Setting, Note };
    Kind kind = Kind::Entry;
    int16_t index = 0;  // Entry: entries_ index; Setting: SettingRow; Section: label index
    int16_t y = 0;      // top, relative to the list band of its page
    int16_t height = 0;
  };
  struct Entry {
    psram::String name;
    uint32_t size = 0;
    uint8_t flags = 0;  // kEntry* bits
  };
  static constexpr uint8_t kEntryDir = 1 << 0;
  static constexpr uint8_t kEntryIndexed = 1 << 1;
  static constexpr uint8_t kEntryInScope = 1 << 2;
  static constexpr uint8_t kEntryImage = 1 << 3;  // a page of the image-folder book being browsed
  enum class SettingRow : uint8_t {
    ReadingSettings,
    KOReader,
    Scope,
    AutoScan,
    ShowHidden,
    DefaultSort,
    View,
    Rebuild,
    ClearCache,
    About,
    DailyGoal,  // 2.5.5: 主页's 阅读目标
    YearGoal,
  };
  enum class Job : uint8_t { None, ClearCache };
  // 主页's facts, read on the loop side (阅读统计, the book's cache): never while painting.
  struct HomeStats {
    bool signedIn = false;    // reading time counts only while a BoBo account is signed in (D6)
    bool clockValid = false;  // and the days are known
    uint32_t today = 0, week = 0, total = 0;  // seconds
    int left = -1;            // minutes left of the hero at its pace, -1 unknown
    int streak = 0, best = 0; // days in a row that met the goal
    boboread::goal::Dot week7[7]{};
    std::string chapter;      // the hero's chapter at its saved place
    unsigned yearFinished = 0;  // books finished this year (yearBooks_ holds the latest few)
  };
  static constexpr int kRecentMax = reading::LocalShelfSource::kRecentMax;
  // Only one tab is visible; the cache checks path and geometry on every paint.
  static constexpr int kHeroSlot = boboread::home::kHeroSlot;
  static constexpr int kRecentSlot = boboread::home::kRecentSlot;

  // --- shell (BoBoReadActivity.cpp) ---
  int statusBottom() const;
  int headRule() const;
  int tabBottom() const;
  int tabTop() const;
  int pagerTop() const;
  // The page's content band: under the head's rule, above the pager.
  int contentTop() const;
  int contentBottom() const;
  void selectTab(Tab tab);
  // The tab bar slot a page belongs to, and the tab of a slot.
  int barIndex() const;
  static Tab barTab(int index);
  void stepTab(int delta);
  void leave();
  void drawStatus();
  // A pushed page's head: the back button, the large title and an aside.
  void drawHead(const char* title, const char* aside);
  void drawTabBar();
  void drawPager(int pages, int page);
  void pageBy(int delta);
  void pollWorkers();
  void startScan(bool fresh = false);
  void showMessage(const char* title, const std::string& message);
  void openDetail(const std::string& path);
  // Opens a book in the reader; leaving it comes back to this tab.
  uint32_t engineRevision_ = 0, recentRevision_ = 0;
  void openBook(const std::string& path, const std::string& engine = "");
  bool handleSwipe();
  void runJob();
  // Paints a book's cover art into `box` (HomeCoverCache slot `slot`), flat:
  // no frame. False when there is no art (yet): the page draws its no-art cover.
  bool paintArt(const boboread::flat::Box& box, int slot, const reading::ShelfItem& item);

  // --- 主页 (BoBoReadHome.cpp) ---
  void refreshHome();
  void homeTap(int x, int y);
  void homeLongPress(int x, int y);
  void homeActivate(boboread::home::Target target, int index, bool details);
  void homeButtons();
  // Another screen of the flow (+1 / -1); false at either end.
  bool homeScreen(int delta);
  // 之前读过: the next / previous card at the margin.
  bool homeCarousel(int delta);
  void bookMenu(const std::string& path, const std::string& title);
  void chooseDailyGoal();
  void chooseYearGoal();
  void openStats();
  void signIn();
  void drawHome();

  // --- 书库 (BoBoReadActivity.cpp) ---
  bool listView() const;
  void updateLayout();
  void libraryTap(int x, int y);
  void libraryLongPress(int x, int y);
  void libraryButtons();
  void libraryItemAt(int index);
  void libraryMenu(int index);
  // API 8 打开方式: the reading engines for a book, and the one-time pick.
  void librarySearch();
  void libraryMore();
  // The sort orders; `filters`: 书库's 排序 button, its filters too (UI.md D3).
  void chooseSort(bool filters = false);
  // 书库's 新 tag: the first firstSeen of the index that counts as new (persisted;
  // set to the index's next one the first time BoBo阅读 sees an index).
  void syncNewSince();
  void setFilter(int filter);
  void toggleView();
  void markBook(const std::string& path, uint32_t size, bool finished);
  void confirmDelete(const std::string& path);
  void drawLibrary();
  void bookStatus(const reading::ShelfItem& item, size_t index, char* out, size_t size) const;

  // --- 搜索 (BoBoReadSearch.cpp) ---
  // Entering 搜索 shows every book that matches its query; leaving it gives 书库 its filter back.
  void enterSearch();
  void leaveSearch();
  void searchEdit();
  void searchAction(int row);
  int searchRows(int* actions) const;
  void searchTap(int x, int y);
  void searchLongPress(int x, int y);
  void searchButtons();
  int searchTargets() const;
  void drawSearch();

  // --- 浏览 (BoBoReadBrowse.cpp) ---
  void loadBrowse(const std::string& selectName = {});
  void enterFolder(const std::string& name);
  void browseUp();
  std::string entryPath(const Entry& entry) const;
  void browseActivate(int entryIndex);
  void browseMenu(int entryIndex);
  void addToLibrary(int entryIndex);
  void useFolderAsLibrary(const std::string& folder);
  void layoutBrowse();
  void drawBrowse();
  void drawCrumbs(int top, int height, int right);
  void drawEntryRow(const Entry& entry, int top, int height, bool focused);

  // --- 设置 (BoBoReadSettings.cpp) ---
  void layoutSettings();
  void settingActivate(SettingRow row);
  std::string settingSubtitle(SettingRow row) const;
  std::string settingValue(SettingRow row) const;
  void refreshKOReaderStatus();
  void openKOReader();
  void chooseScope();
  void confirmRebuild();
  void confirmClearCache();
  void showAbout();
  void drawSettings();
  void drawSettingRow(SettingRow row, int top, int height, bool focused, bool rule);

  // --- row lists (浏览, 设置) ---
  int rowsTop(Tab tab) const;
  void paginate(int band);
  int rowsPageEnd() const;
  int rowAt(int x, int y) const;
  void rowsStep(int direction);
  void rowsTurnPage(int delta);
  void drawSection(const char* label, int top, int height);

  reading::LocalShelfSource source_;
  reading::ShelfGridCache cache_;
  reading::ShelfGridView view_;

  Tab tab_ = Tab::Home;
  // 主页
  HomeStats home_;
  std::vector<reading::ShelfItem> yearBooks_;  // finished this year, latest first (<= kYearSlots)
  boboread::home::Hits homeHits_;              // the drawn screen's targets (render task writes)
  int homeScreen_ = 0;
  int homeCarousel_ = 0;
  int homeSelected_ = 0;  // button cursor: a homeHits_ index
  // The next paint places the cursor once the screen's targets are known: on its last
  // one (entered from below), on homeFocusTarget_ (the strip turned) or on homeSelected_.
  bool homeFocusResolve_ = true;
  bool homeFocusLast_ = false;
  boboread::home::Target homeFocusTarget_ = boboread::home::Target::None;
  // 浏览
  std::string browseDir_ = "/";
  std::string browseSelect_;  // the entry a book was opened from
  std::vector<Entry, psram::Allocator<Entry>> entries_;
  unsigned folderCount_ = 0, bookCount_ = 0;  // of entries_
  bool picking_ = false;  // choosing the 书库位置 folder
  // 浏览 / 设置 rows, paged like the App Store's (one per entry of a folder: PSRAM).
  std::vector<Row, psram::Allocator<Row>> rows_;
  std::vector<int> pageStart_{0};
  int rowsPage_ = 0;
  int rowSelected_ = -1;  // button cursor, a rows_ index; -1 = none
  // 设置
  std::string koreaderStatus_;
  bool koreaderAvailable_ = false;
  // 书库: the button cursor on the title row (0 none, 1 排序, 2 "…").
  int libraryHead_ = 0;
  // 搜索
  std::string searchQuery_;
  int searchFocus_ = 0;    // button cursor: 0 the field, 1 + i a row / result
  int libraryFilter_ = 0;  // 书库's filter while 搜索 lists every book
  boboread::BoBoSearchUi::Hits searchHits_{};
  // Round buttons of the title rows.
  Rect settingsRect_{}, goalRect_{}, backRect_{};
  // E-ink: the next frame is a HALF refresh (tab change, back from the reader);
  // FAST frames since the last HALF one (render task only).
  std::atomic<bool> halfNext_{true};
  int fastCount_ = 0;

  // Tap targets, recorded by render().
  Rect pathUpRect_{}, useFolderRect_{}, pagerRect_{};
  boboread::BoBoLibraryUi::Hits libraryHits_{};

  bool scanning_ = false;
  boboread::VisibleBookCovers visibleCovers_;
  Job job_ = Job::None;
  std::atomic<bool> busyDrawn_{false};
  std::string pendingDetail_;
};

namespace boboread {
// BOBOREAD:BROWSE:<dir> | OPEN:<path> | DETAIL:<path> | HOME | SETTINGS |
// LIBRARY | SEARCH | STATUS (the serial BOBOREAD: command's arguments past
// SCAN and LIST). False for anything else.
bool serialCommand(const char* arg);
}  // namespace boboread
