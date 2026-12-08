#include <Arduino.h>
#include <GfxRenderer.h>
#include <HapticManager.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/weread/WeReadPageWindow.h"

// Only rendering/storage/navigation effects are doubled. Hit handling below is
// extracted verbatim from production by run_tests.py; HAL and input are real.
struct Rect {
  int x = 0, y = 0, width = 0, height = 0;
};
namespace ui {
constexpr int pick(int s3, int plus) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  return plus;
#else
  return s3;
#endif
}
}  // namespace ui
namespace wrui {
constexpr int kSearchH = 40;
bool contains(const Rect& r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height; }
}  // namespace wrui
enum class WeReadTab { Discover, Shelf, Me };
struct ActivityManager {
  int switches = 0;
  WeReadTab last = WeReadTab::Shelf;
  void goToWeRead(WeReadTab tab) {
    ++switches;
    last = tab;
  }
} activityManager;
namespace WeReadTabBar {
constexpr int kHeight = 80;
int top(const GfxRenderer&);
Rect capsule(const GfxRenderer&);
int slotWidth(const GfxRenderer&);
bool handleTap(const GfxRenderer&, int, int, WeReadTab, int&);
}  // namespace WeReadTabBar
struct Base {
  GfxRenderer& renderer;
  MappedInputManager& mappedInput;
  int updates = 0, actions = 0;
  Base(GfxRenderer& r, MappedInputManager& i) : renderer(r), mappedInput(i) {}
  void requestUpdate() { ++updates; }
  void finish() { ++actions; }
};
constexpr int kPagerHeight = 64;
struct WeReadTextActivity : Base {
  using Base::Base;
  int page_ = 0, rows_ = 3;
  std::vector<int> lines_ = std::vector<int>(8);
  void loop();
};
struct ShelfBook {
  std::string id;
};
struct ShelfSourceStub {
  std::vector<ShelfBook> books = {{"a"}, {"b"}, {"c"}, {"d"}, {"e"}};
  const auto& items() const { return books; }
};
struct ShelfViewStub {
  const ShelfSourceStub& source;
  int currentPage = 0;
  int page() const { return currentPage; }
  bool turnPage(int delta) {
    const int next = currentPage + delta;
    if (next < 0 || next * 4 >= static_cast<int>(source.items().size())) return false;
    currentPage = next;
    return true;
  }
  int itemAt(int x, int y) const { return x >= 100 && x < 150 && y >= 200 && y < 250 ? currentPage * 4 : -1; }
};
struct WeReadShelfActivity : Base {
  using Base::Base;
  bool isSyncing_ = false, waitingForWifi_ = false, selecting_ = true;
  ShelfSourceStub source_;
  ShelfViewStub view_{source_};
  std::vector<std::string> selectedIds_;
  Rect cancelAction_{10, 100, 30, 30}, selectAllAction_{50, 100, 30, 30};
  Rect downloadAction_{90, 100, 30, 30}, deleteAction_{130, 100, 30, 30};
  void setSelecting(bool on) { selecting_ = on; }
  void toggleSelected(const std::string& id) {
    auto it = std::find(selectedIds_.begin(), selectedIds_.end(), id);
    if (it == selectedIds_.end())
      selectedIds_.push_back(id);
    else
      selectedIds_.erase(it);
  }
  void downloadSelected() { ++actions; }
  void deleteSelected() { ++actions; }
  void turnPage(int);
  bool handleSelectTap(int, int);
  void normalTap();
};
struct DiscoverLayout {
  int searchY = 80;
  bool recent = true;
  size_t pageSize() const { return 4; }
  Rect recentCover(size_t i) const { return {20 + int(i) * 60, 150, 50, 50}; }
  Rect item(size_t i) const { return {20 + int(i) * 60, 300, 50, 50}; }
};
DiscoverLayout layout(const GfxRenderer&, bool recent) { return {80, recent}; }
namespace WeReadBackground {
enum class Job { Recommendations };
}
struct WeReadDiscoverActivity : Base {
  using Base::Base;
  size_t recommendationOffset_ = 0, searchOffset_ = 0, bookCount = 5;
  bool searching_ = false, requestPending_ = false;
  std::vector<int> recent_ = {0};
  Rect pill_{300, 230, 100, 40};
  size_t offset() const { return searching_ ? searchOffset_ : recommendationOffset_; }
  size_t count() const { return bookCount; }
  size_t pageSize() const { return 4; }
  bool showRecent() const { return true; }
  void showPage() { requestUpdate(); }
  void queue(WeReadBackground::Job) { requestPending_ = true; }
  void closeSearch() {
    searching_ = false;
    ++actions;
  }
  void openKeyboard() { ++actions; }
  void openRecent(size_t) { ++actions; }
  void openBook(size_t) { ++actions; }
  void nextPage();
  void previousPage();
  void touch();
};
namespace HeaderActionTapTarget {
bool contains(int, int) { return false; }
}  // namespace HeaderActionTapTarget
namespace WeReadHeaderAction {
bool contains(int, int, int) { return false; }
}  // namespace WeReadHeaderAction
struct WeReadMeActivity : Base {
  using Base::Base;
  enum class MainRow { Account, ReadingStats, ReadingSettings, StorageManager, Sync, Home, Count };
  enum class SubMenu { Main, ReadingStats, ReadingRanking, ReadingPreferences };
  static constexpr int kDetailRowHeight = ui::pick(72, 90);
  static constexpr int kPagerHeight = ui::pick(64, 80);
  SubMenu subMenu_ = SubMenu::Main;
  bool statisticsOnly_ = false;
  int detailsRowY_ = 400, detailsRows_ = 2, rankingPage_ = 0;
  struct RankedBook {
    std::string title;
  };
  struct Stats {
    std::vector<RankedBook> longest = {{"a"}, {"b"}, {"c"}, {"d"}, {"e"}};
  } stats_;
  int profileY_ = 80, profileH_ = 60, menuStartY_ = 220, menuRowH_ = 50, selectedIndex_ = 0;
  void activateMainRow(int) { ++actions; }
  void syncPersonalData() { ++actions; }
  void touch();
};
struct WeReadBookActivity : Base {
  using Base::Base;
  Rect back_{10, 100, 30, 30}, readAction_{50, 100, 30, 30}, shelfAction_{90, 100, 30, 30};
  Rect introLink_{130, 100, 30, 30}, highlightsLink_{170, 100, 30, 30}, reviewsLink_{210, 100, 30, 30};
  bool enabled = true, skillActive_ = false, skillPending_ = false, reviewsLoaded_ = false;
  std::vector<int> reviews_;
  struct Runner {
    bool active = false;
    bool busy() const { return active; }
  } runner_;
  bool actionEnabled() const { return enabled; }
  void read() { ++actions; }
  void addToShelf() { ++actions; }
  void openBookText(bool) { ++actions; }
  void openCommunity() { ++actions; }
  void touch();
};

#include "WeReadTouch.inc"

template <class Action>
void tap(HalGPIO& gpio, MappedInputManager& input, Action action, int x, int y, unsigned expected = 1) {
  fakeNow += 100;
  gpio.x = x;
  gpio.y = y;
  gpio.tap = true;
  input.update();
  const auto before = HapticManager::getInstance().pulses;
  action();
  assert(HapticManager::getInstance().pulses == before + expected);
  gpio.tap = false;
}

int main() {
  HalGPIO gpio;
  GfxRenderer renderer;
  MappedInputManager input(gpio, renderer);
  const auto pill = WeReadTabBar::capsule(renderer);
  const int bottom = renderer.getScreenHeight() - 20;
  const int prev = pill.x + 2, next = pill.x + pill.width - 2;
  const int side = ui::pick(24, 32);
  const int discover = side + WeReadTabBar::slotWidth(renderer) / 2;
  const int shelf = discover + WeReadTabBar::slotWidth(renderer);
  const int me = shelf + WeReadTabBar::slotWidth(renderer);

  WeReadShelfActivity s(renderer, input);
  tap(gpio, input, [&] { s.normalTap(); }, shelf, bottom, 0);
  tap(gpio, input, [&] { s.normalTap(); }, 1, bottom, 0);
  tap(gpio, input, [&] { s.normalTap(); }, discover, bottom);
  assert(activityManager.switches == 1 && activityManager.last == WeReadTab::Discover);
  tap(gpio, input, [&] { s.normalTap(); }, prev, bottom, 0);
  tap(gpio, input, [&] { s.normalTap(); }, next, bottom);
  assert(s.view_.page() == 1);
  tap(gpio, input, [&] { s.normalTap(); }, next, bottom, 0);
  s.isSyncing_ = true;
  tap(gpio, input, [&] { s.normalTap(); }, prev, bottom, 0);
  s.isSyncing_ = false;
  s.waitingForWifi_ = true;
  tap(gpio, input, [&] { s.normalTap(); }, prev, bottom, 0);
  s.waitingForWifi_ = false;
  tap(gpio, input, [&] { s.normalTap(); }, prev, bottom);
  tap(gpio, input, [&] { s.handleSelectTap(shelf, bottom); }, shelf, bottom, 0);
  tap(gpio, input, [&] { s.handleSelectTap(1, bottom); }, 1, bottom, 0);
  tap(gpio, input, [&] { s.handleSelectTap(prev, bottom); }, prev, bottom, 0);
  tap(gpio, input, [&] { s.handleSelectTap(next, bottom); }, next, bottom);
  tap(gpio, input, [&] { s.handleSelectTap(next, bottom); }, next, bottom, 0);
  tap(gpio, input, [&] { s.handleSelectTap(discover, bottom); }, discover, bottom);
  assert(activityManager.switches == 2);
  tap(gpio, input, [&] { s.handleSelectTap(110, 220); }, 110, 220);
  assert(s.selectedIds_.size() == 1);
  tap(gpio, input, [&] { s.handleSelectTap(95, 110); }, 95, 110);
  tap(gpio, input, [&] { s.handleSelectTap(135, 110); }, 135, 110);
  tap(gpio, input, [&] { s.handleSelectTap(55, 110); }, 55, 110);
  tap(gpio, input, [&] { s.handleSelectTap(15, 110); }, 15, 110);
  s.source_.books.clear();
  s.selectedIds_.clear();
  tap(gpio, input, [&] { s.handleSelectTap(55, 110); }, 55, 110, 0);
  tap(gpio, input, [&] { s.handleSelectTap(95, 110); }, 95, 110, 0);

  WeReadDiscoverActivity d(renderer, input);
  tap(gpio, input, [&] { d.touch(); }, 400, 500, 0);
  tap(gpio, input, [&] { d.touch(); }, discover, bottom, 0);
  tap(gpio, input, [&] { d.touch(); }, 100, 90);
  tap(gpio, input, [&] { d.touch(); }, 30, 160);
  tap(gpio, input, [&] { d.touch(); }, 30, 310);
  assert(d.actions == 3);
  tap(gpio, input, [&] { d.touch(); }, prev, bottom, 0);
  tap(gpio, input, [&] { d.touch(); }, next, bottom);
  assert(d.offset() == 4 && !d.requestPending_);
  tap(gpio, input, [&] { d.touch(); }, next, bottom);  // accepted new batch without changing offset
  assert(d.offset() == 4 && d.requestPending_);
  tap(gpio, input, [&] { d.touch(); }, next, bottom, 0);  // repeated pending request
  assert(d.offset() == 4 && d.requestPending_);
  tap(gpio, input, [&] { d.touch(); }, 310, 240, 0);  // already queued batch
  d.requestPending_ = false;
  tap(gpio, input, [&] { d.touch(); }, 310, 240);  // accepted new batch
  assert(d.requestPending_);
  d.requestPending_ = false;
  d.searching_ = true;
  d.bookCount = 1;
  tap(gpio, input, [&] { d.touch(); }, next, bottom, 0);  // single-page search
  assert(d.offset() == 0 && !d.requestPending_);
  tap(gpio, input, [&] { d.touch(); }, 310, 240);
  assert(!d.searching_);

  WeReadMeActivity m(renderer, input);
  tap(gpio, input, [&] { m.touch(); }, 30, 90);
  tap(gpio, input, [&] { m.touch(); }, 30, 325);
  assert(m.actions == 2);
  tap(gpio, input, [&] { m.touch(); }, 30, 180, 0);
  tap(gpio, input, [&] { m.touch(); }, me, bottom, 0);
  tap(gpio, input, [&] { m.touch(); }, next, bottom, 0);

  // Verbatim statistics branches: both detail links and real ranking page changes.
  using SubMenu = WeReadMeActivity::SubMenu;
  m.subMenu_ = SubMenu::ReadingStats;
  m.rankingPage_ = 2;
  tap(gpio, input, [&] { m.touch(); }, 30, m.detailsRowY_ - 1, 0);
  assert(m.subMenu_ == SubMenu::ReadingStats && m.rankingPage_ == 2);
  tap(gpio, input, [&] { m.touch(); }, 30, m.detailsRowY_ + 1);
  assert(m.subMenu_ == SubMenu::ReadingRanking && m.rankingPage_ == 0);
  tap(gpio, input, [&] { m.touch(); }, 10, bottom, 0);
  tap(gpio, input, [&] { m.touch(); }, 400, bottom);
  assert(m.rankingPage_ == 1);
  tap(gpio, input, [&] { m.touch(); }, 400, bottom);
  assert(m.rankingPage_ == 2);
  tap(gpio, input, [&] { m.touch(); }, 400, bottom, 0);
  tap(gpio, input, [&] { m.touch(); }, 400, 300, 0);
  tap(gpio, input, [&] { m.touch(); }, renderer.getScreenWidth() / 2, bottom, 0);
  assert(m.rankingPage_ == 2);
  fakeNow += 100;
  gpio.released[HalGPIO::BTN_UP] = true;
  const auto beforeStatsKey = HapticManager::getInstance().pulses;
  m.touch();
  assert(m.rankingPage_ == 1 && HapticManager::getInstance().pulses == beforeStatsKey);
  gpio.released[HalGPIO::BTN_UP] = false;
  fakeNow += 100;
  gpio.released[HalGPIO::BTN_DOWN] = true;
  m.touch();
  assert(m.rankingPage_ == 2 && HapticManager::getInstance().pulses == beforeStatsKey);
  gpio.released[HalGPIO::BTN_DOWN] = false;
  gpio.released[HalGPIO::BTN_UP] = true;
  tap(gpio, input, [&] { m.touch(); }, 400, 300, 0);  // unrelated touch cannot confirm a key release
  assert(m.rankingPage_ == 1);
  gpio.released[HalGPIO::BTN_UP] = false;
  tap(gpio, input, [&] { m.touch(); }, 10, bottom);
  assert(m.rankingPage_ == 0);
  m.subMenu_ = SubMenu::ReadingStats;
  m.rankingPage_ = 1;
  tap(gpio, input, [&] { m.touch(); }, 30, m.detailsRowY_ + WeReadMeActivity::kDetailRowHeight + 1);
  assert(m.subMenu_ == SubMenu::ReadingPreferences && m.rankingPage_ == 0);
  m.subMenu_ = SubMenu::ReadingRanking;
  m.stats_.longest.clear();
  tap(gpio, input, [&] { m.touch(); }, 400, bottom, 0);
  tap(gpio, input, [&] { m.touch(); }, 10, bottom, 0);
  assert(m.rankingPage_ == 0);
  m.stats_.longest = {{"a"}, {"b"}, {"c"}};
  m.subMenu_ = SubMenu::Main;

  WeReadBookActivity b(renderer, input);
  for (int x : {15, 55, 95, 135, 175, 215}) tap(gpio, input, [&] { b.touch(); }, x, 110);
  assert(b.actions == 6);
  tap(gpio, input, [&] { b.touch(); }, 300, 300, 0);
  b.enabled = false;
  tap(gpio, input, [&] { b.touch(); }, 55, 110, 0);
  b.skillPending_ = true;
  tap(gpio, input, [&] { b.touch(); }, 95, 110, 0);
  tap(gpio, input, [&] { b.touch(); }, 215, 110, 0);
  b.skillPending_ = false;
  b.reviewsLoaded_ = true;
  tap(gpio, input, [&] { b.touch(); }, 215, 110, 0);

  WeReadTextActivity t(renderer, input);
  tap(gpio, input, [&] { t.loop(); }, 10, bottom, 0);
  tap(gpio, input, [&] { t.loop(); }, 400, bottom);
  tap(gpio, input, [&] { t.loop(); }, 400, bottom);
  assert(t.page_ == 2);
  tap(gpio, input, [&] { t.loop(); }, 400, bottom, 0);
  tap(gpio, input, [&] { t.loop(); }, 400, 300, 0);
  fakeNow += 100;
  gpio.released[HalGPIO::BTN_UP] = true;
  const auto beforeKey = HapticManager::getInstance().pulses;
  t.loop();
  assert(t.page_ == 1 && HapticManager::getInstance().pulses == beforeKey);
  gpio.released[HalGPIO::BTN_UP] = false;

  // Accepted replay actions still navigate, but the common HAL mute wins.
  const auto beforeReplay = HapticManager::getInstance().pulses;
  fakeNow += 100;
  MappedInputManager::beginReplay(0);
  MappedInputManager::injectTap(100, 90);
  d.touch();
  MappedInputManager::injectTap(30, 90);
  m.touch();
  m.subMenu_ = SubMenu::ReadingStats;
  MappedInputManager::injectTap(30, m.detailsRowY_ + 1);
  m.touch();
  assert(m.subMenu_ == SubMenu::ReadingRanking && m.rankingPage_ == 0);
  MappedInputManager::injectTap(400, bottom);
  m.touch();
  assert(m.rankingPage_ == 1);
  m.subMenu_ = SubMenu::ReadingStats;
  MappedInputManager::injectTap(30, m.detailsRowY_ + WeReadMeActivity::kDetailRowHeight + 1);
  m.touch();
  assert(m.subMenu_ == SubMenu::ReadingPreferences && m.rankingPage_ == 0);
  d.bookCount = 5;
  d.requestPending_ = false;
  MappedInputManager::injectTap(next, bottom);
  d.touch();
  assert(d.offset() == 4 && d.requestPending_);
  MappedInputManager::injectTap(135, 110);
  b.touch();
  MappedInputManager::injectTap(400, bottom);
  t.loop();
  MappedInputManager::injectTap(me, bottom);
  s.normalTap();
  MappedInputManager::endReplay();
  assert(HapticManager::getInstance().pulses == beforeReplay);
  std::puts(
      "Actual WeRead touch branches: tabs, accepted actions, paging boundaries, selection, keys and replay passed");
}
