#include "BoBoReadActivity.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iterator>
#include <utility>
#include <variant>

#include "BoBoBookDetailActivity.h"
#include "BoBoLibraryUi.h"
#include "BoBoReadUi.h"
#include "BoBoTitleFont.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "RecentBooksStore.h"
#include "activities/MainTab.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/AppEngines.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"
#include "reading/BookStatusStore.h"
#include "reading/ChoiceActivity.h"
#include "reading/ComicBooks.h"
#include "reading/LibraryEvents.h"
#include "reading/LibraryScanner.h"
#include "util/TimeUtils.h"
#include <bobo/time.h>
namespace chrome = ui::chrome;
namespace flat = boboread::flat;
namespace layout = boboread::layout;
using boboread::BoBoLibraryUi;
using reading::LocalShelfSource;

namespace {
// Confirm held this long opens the item menu (button boards).
constexpr unsigned long kHoldMs = 700;

// 书库's filters, in the 排序 button's menu after the sort orders (UI.md D3): 全部 / 在读 / 读完 / 未读 / 漫画.
constexpr LocalShelfSource::Filter kMenuFilters[] = {
    LocalShelfSource::Filter::All, LocalShelfSource::Filter::Reading, LocalShelfSource::Filter::Finished,
    LocalShelfSource::Filter::Unread, LocalShelfSource::Filter::Comic};
constexpr StrId kFilterLabels[] = {StrId::STR_BOBOREAD_TAB_ALL, StrId::STR_BOBOREAD_FILTER_READING,
                                   StrId::STR_BOBOREAD_FILTER_FINISHED, StrId::STR_BOBOREAD_UNREAD,
                                   StrId::STR_BOBOREAD_FILTER_COMIC};
static_assert(std::size(kMenuFilters) == std::size(kFilterLabels));
constexpr StrId kSortLabels[4] = {StrId::STR_BOBOREAD_SORT_RECENT, StrId::STR_BOBOREAD_SORT_TITLE,
                                  StrId::STR_BOBOREAD_AUTHOR, StrId::STR_BOBOREAD_SORT_ADDED};
constexpr int kFilterCount = static_cast<int>(LocalShelfSource::Filter::Comic) + 1;

// Where the app was when a book opened: the reader replaces this screen, and
// leaving it builds a new one. Process lifetime (a silent restart starts over).
struct Memory {
  BoBoReadActivity::Tab tab = BoBoReadActivity::Tab::Home;
  // A book was opened from here: the next screen comes back to `tab` (else 首页).
  bool resume = false;
  int filter = 0;  // 书库's
  int librarySelected = 0;
  std::string searchQuery;
  std::string browseDir = "/";
  std::string browseSelect;
  std::string pendingDetail;
  // openOn(): applied by the next onEnter, after the screen it replaces saved its own state.
  bool pending = false;
  BoBoReadActivity::Tab pendingTab = BoBoReadActivity::Tab::Home;
  std::string pendingDir;
  std::string pendingSelect;
};
Memory s_memory;

int percentOf(const uint32_t permille) {
  return static_cast<int>(std::max<uint32_t>(1, std::min<uint32_t>(1000, permille) / 10));
}

// Days since 1970-01-01 of a civil date (H. Hinnant's days_from_civil).
long daysFromCivil(int y, const unsigned m, const unsigned d) {
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<long>(doe) - 719468;
}

// 今天 / 3 天前 / 11月3日 for a UTC time; false without a set clock.
bool relativeDay(const uint32_t utc, char* out, const size_t size) {
  const time_t now = time(nullptr);
  if (!utc || now < 1700000000) return false;
  std::tm then{}, today{};
  if (!TimeUtils::getLocalDateTime(utc, then) || !TimeUtils::getLocalDateTime(static_cast<uint32_t>(now), today))
    return false;
  const long days = daysFromCivil(today.tm_year + 1900, today.tm_mon + 1, today.tm_mday) -
                    daysFromCivil(then.tm_year + 1900, then.tm_mon + 1, then.tm_mday);
  if (days < 0) return false;
  if (days == 0)
    snprintf(out, size, "%s", tr(STR_BOBOREAD_TODAY));
  else if (days < 7)
    snprintf(out, size, tr(STR_BOBOREAD_DAYS_AGO_FMT), static_cast<int>(days));
  else
    snprintf(out, size, tr(STR_BOBOREAD_MONTH_DAY_FMT), then.tm_mon + 1, then.tm_mday);
  return true;
}
}  // namespace

// --- serial ---------------------------------------------------------------------------

namespace boboread {
bool serialCommand(const char* arg) {
  const std::string command(arg ? arg : "");
  const auto folderOf = [](const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == 0 || slash == std::string::npos ? std::string("/") : path.substr(0, slash);
  };
  if (command.rfind("BROWSE:", 0) == 0) {
    std::string dir = command.substr(7);
    if (dir.empty()) dir = "/";
    BoBoReadActivity::openOn(BoBoReadActivity::Tab::Browse, dir);
    activityManager.goToBoBoRead();
    logSerial.printf("OK:BOBOREAD_BROWSE %s\n", dir.c_str());
    return true;
  }
  if (command.rfind("OPEN:", 0) == 0 || command.rfind("DETAIL:", 0) == 0) {
    const bool open = command[0] == 'O';
    const std::string path = command.substr(open ? 5 : 7);
    if (path.empty() || !bobo::storage::exists(path.c_str())) {
      logSerial.printf("ERR:BOBOREAD_NO_FILE %s\n", path.c_str());
      return true;
    }
    if (open) {
      BoBoReadActivity::openOn(BoBoReadActivity::Tab::Browse, folderOf(path));
      s_memory.pendingSelect = path.substr(path.find_last_of('/') + 1);
      reading::openLocalBook(path);
    } else {
      BoBoReadActivity::openOn(BoBoReadActivity::Tab::Library);
      BoBoReadActivity::openDetailOnEnter(path);
      activityManager.goToBoBoRead();
    }
    logSerial.printf("OK:BOBOREAD_%s %s\n", open ? "OPEN" : "DETAIL", path.c_str());
    return true;
  }
  if (command == "HOME" || command == "SETTINGS" || command == "LIBRARY" || command == "SEARCH") {
    BoBoReadActivity::openOn(command == "HOME"       ? BoBoReadActivity::Tab::Home
                             : command == "SETTINGS" ? BoBoReadActivity::Tab::Settings
                             : command == "SEARCH"   ? BoBoReadActivity::Tab::Search
                                                     : BoBoReadActivity::Tab::Library);
    activityManager.goToBoBoRead();
    logSerial.printf("OK:BOBOREAD_%s\n", command.c_str());
    return true;
  }
  if (command == "STATUS") {
    reading::LocalShelfSource source;
    source.refresh();
    logSerial.printf("BOBOREAD_STATUS:books=%u reading=%u finished=%u indexed=%d dirty=%d scanning=%d root=%s\n",
                     unsigned(source.bookCount()), source.readingCount(), source.finishedCount(),
                     source.hasIndex() ? 1 : 0, library::isLibraryIndexDirty() ? 1 : 0,
                     reading::LibraryScanner::instance().busy() ? 1 : 0, reading::libraryRoot().c_str());
    return true;
  }
  return false;
}
}  // namespace boboread

void BoBoReadActivity::openOn(const Tab tab, const std::string& browseDir) {
  s_memory.pending = true;
  s_memory.pendingTab = tab;
  s_memory.pendingDir = browseDir;
  s_memory.pendingSelect.clear();
}

void BoBoReadActivity::openDetailOnEnter(const std::string& path) { s_memory.pendingDetail = path; }

// --- lifecycle ------------------------------------------------------------------------

BoBoReadActivity::BoBoReadActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("BoBoRead", renderer, mappedInput), view_(renderer, cache_) {
  view_.setSource(&source_);
}

BoBoReadActivity::~BoBoReadActivity() = default;

void BoBoReadActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock;
    boboread::attachTitleFont(renderer);
  }
  // Back from a book: clear its greys and page turns (one HALF, the black flash). From any other screen a FAST
  // refresh draws over it cleanly enough; every kFastPerHalf FAST ones still end in a HALF.
  halfNext_.store(activityManager.enteredFromReader());
  fastCount_ = 0;
  cache_.ensure(renderer);
  if (s_memory.pending) {
    s_memory.pending = false;
    s_memory.tab = s_memory.pendingTab;
    if (!s_memory.pendingDir.empty()) {
      s_memory.browseDir = s_memory.pendingDir;
      s_memory.browseSelect = s_memory.pendingSelect;
    }
  } else if (!s_memory.resume) {
    s_memory.tab = Tab::Home;  // a fresh open starts on 首页; back from a book, where it was opened
  }
  s_memory.resume = false;
  tab_ = s_memory.tab;
  browseDir_ = s_memory.browseDir.empty() ? "/" : s_memory.browseDir;
  browseSelect_ = s_memory.browseSelect;
  pendingDetail_ = std::move(s_memory.pendingDetail);
  s_memory.pendingDetail.clear();
  // The book just closed in the reader: its saved position decides 在读 / 读完.
  const auto& recent = RECENT_BOOKS.getBooks();
  if (!recent.empty() && !recentbooks::isAppEntry(recent.front()) &&
      recent.front().path.rfind(BOBO_SD_DATA_DIR "/", 0) != 0) {
    LocalShelfSource::BookInfo info;
    LocalShelfSource::describe(recent.front().path, info);
  }
  source_.setSort(static_cast<LocalShelfSource::Sort>(
      std::min<uint8_t>(SETTINGS.boboReadSort, CrossPointSettings::BOBOREAD_SORT_COUNT - 1)));
  libraryFilter_ = std::clamp(s_memory.filter, 0, kFilterCount - 1);
  source_.setFilter(static_cast<LocalShelfSource::Filter>(libraryFilter_));
  searchQuery_ = s_memory.searchQuery;
  engineRevision_ = apps::engines::catalogRevision();
  recentRevision_ = RECENT_BOOKS.revision();
  if (tab_ == Tab::Search) enterSearch();
  source_.refresh();
  syncNewSince();
  updateLayout();
  view_.reset();
  if (tab_ == Tab::Library || tab_ == Tab::Search) view_.setSelected(s_memory.librarySelected);
  auto& scanner = reading::LibraryScanner::instance();
  // Books that arrived since the last walk (transfer, USB, a card reader) show
  // up after this one; so does a 书库位置 changed on the web settings page.
  const bool rootChanged = scanner.scannedThisBoot() && !scanner.busy() && scanner.lastRoot() != reading::libraryRoot();
  if (!source_.hasIndex() || source_.formatsChanged() || library::isLibraryIndexDirty() || rootChanged ||
      (SETTINGS.boboReadAutoScan && !scanner.scannedThisBoot()))
    startScan();
  scanning_ = scanner.busy();
  if (tab_ == Tab::Home) refreshHome();
  if (tab_ == Tab::Browse) loadBrowse(browseSelect_);
  if (tab_ == Tab::Settings) layoutSettings();
  requestUpdate();
}

void BoBoReadActivity::onExit() {
  s_memory.tab = picking_ ? Tab::Settings : tab_;
  s_memory.filter = tab_ == Tab::Search ? libraryFilter_ : static_cast<int>(source_.filter());
  s_memory.librarySelected = view_.selected();
  s_memory.searchQuery = searchQuery_;
  s_memory.browseDir = browseDir_;
  s_memory.browseSelect = browseSelect_;
  visibleCovers_.clear();
  reading::BookStatusStore::instance().save();
  cache_.release();
  entries_.clear();
  rows_.clear();
  {
    RenderLock lock;  // the next screen may be drawing on the render task
    boboread::releaseTitleFont(renderer);
  }
  Activity::onExit();
}

// --- shell ----------------------------------------------------------------------------

int BoBoReadActivity::statusBottom() const {
  return UITheme::getInstance().getMetrics().topPadding + MainTabs::statusBarHeight;
}

int BoBoReadActivity::headRule() const { return statusBottom() + boboread::kHeadH; }

// The icon tab bar sits just above the screen edge on touch boards and above
// the button hints elsewhere.
int BoBoReadActivity::tabBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return renderer.getScreenHeight() - (mappedInput.hasTouch() ? layout::kit::kTabInset : m.buttonHintsHeight);
}

// The floating capsule's top: the pages end kClearance above it.
int BoBoReadActivity::tabTop() const { return tabBottom() - layout::kit::kTabH; }

int BoBoReadActivity::pagerTop() const { return tabTop() - boboread::kPagerGap - boboread::kPagerH; }

// Under the large-title row (a pushed page's back button shares it).
int BoBoReadActivity::contentTop() const { return layout::contentTop(flat::kStripBottom); }

int BoBoReadActivity::contentBottom() const { return pagerTop() - ui::pick(8, 10); }

void BoBoReadActivity::requestUpdate(const bool immediate) {
  if (tab_ == Tab::Library || (tab_ == Tab::Search && !searchQuery_.empty())) {
    updateLayout();
    view_.prepare();
  }
  Activity::requestUpdate(immediate);
}

int BoBoReadActivity::barIndex() const {
  switch (tab_) {
    case Tab::Library:
      return 1;
    case Tab::Search:
    case Tab::Browse:
      return 2;
    default:
      return 0;
  }
}

BoBoReadActivity::Tab BoBoReadActivity::barTab(const int index) {
  return index == 1 ? Tab::Library : index == 2 ? Tab::Search : Tab::Home;
}

void BoBoReadActivity::stepTab(const int delta) {
  const int next = barIndex() + delta;
  if (next >= 0 && next < kTabCount && !picking_) selectTab(barTab(next));
}

void BoBoReadActivity::selectTab(const Tab tab) {
  if (tab == tab_ && !picking_) return;
  if (picking_ && tab != Tab::Browse) picking_ = false;
  // Another tab: FAST like any other input (no black flash); the periodic HALF clears what tabs leave behind.
  if (tab_ == Tab::Search && tab != Tab::Search) leaveSearch();
  if (tab == Tab::Search && tab_ != Tab::Search) libraryFilter_ = static_cast<int>(source_.filter());
  tab_ = tab;
  rowSelected_ = -1;
  rowsPage_ = 0;
  homeSelected_ = 0;
  homeScreen_ = 0;
  homeFocusResolve_ = true;
  libraryHead_ = 0;
  switch (tab_) {
    case Tab::Home:
      source_.refresh();
      refreshHome();
      break;
    case Tab::Library:
      source_.refresh();
      view_.invalidatePrepared();
      break;
    case Tab::Browse:
      loadBrowse();
      break;
    case Tab::Settings:
      layoutSettings();
      break;
    case Tab::Search:
      searchFocus_ = 0;
      enterSearch();
      source_.refresh();
      view_.reset();
      view_.invalidatePrepared();
      break;
  }
  requestUpdate();
}

// Back: up a folder, then off a pushed page to its tab, then out of the app.
void BoBoReadActivity::leave() {
  if (tab_ == Tab::Browse && browseDir_ != "/") {
    browseUp();
    return;
  }
  if (picking_) {
    picking_ = false;
    selectTab(Tab::Settings);
    return;
  }
  if (tab_ == Tab::Browse) {
    selectTab(Tab::Search);
    return;
  }
  if (tab_ == Tab::Settings) {
    selectTab(Tab::Home);
    return;
  }
  activityManager.goToApps();
}

void BoBoReadActivity::startScan(const bool fresh) {
  if (reading::LibraryScanner::instance().start(fresh)) scanning_ = true;
}

void BoBoReadActivity::showMessage(const char* title, const std::string& message) {
  std::vector<std::string> options;
  options.emplace_back(tr(STR_CONFIRM));
  auto dialog = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, title ? title : "", message,
                                                  std::move(options), 0);
  if (dialog) startActivityForResult(std::move(dialog), [](const ActivityResult&) {});
}

void BoBoReadActivity::openDetail(const std::string& path) {
  auto detail = makeUniqueNoThrow<BoBoBookDetailActivity>(renderer, mappedInput, path);
  if (!detail) return;
  // 继续阅读 on the page opens the book: the reader then comes back to this tab.
  s_memory.resume = true;
  startActivityForResult(std::move(detail), [this, path](const ActivityResult& result) {
    RenderLock lock;  // result handlers run unlocked; render() reads the shelf
    s_memory.resume = false;
    if (!result.isCancelled && std::holds_alternative<MenuResult>(result.data) &&
        std::get<MenuResult>(result.data).action != BoBoBookDetailActivity::kUnchanged) {
      if (std::get<MenuResult>(result.data).action == BoBoBookDetailActivity::kDeleted) {
        source_.forget(path);
        startScan();
      }
      source_.refresh();
      view_.invalidatePrepared();
      view_.setSelected(std::min(view_.selected(), std::max(0, view_.count() - 1)));
      if (tab_ == Tab::Browse) loadBrowse();
    }
    if (tab_ == Tab::Home) refreshHome();
    requestUpdate();
  });
}

void BoBoReadActivity::pollWorkers() {
  auto& scanner = reading::LibraryScanner::instance();
  bool ok = false;
  library::BuildStats stats;
  if (scanner.take(ok, stats)) {
    scanning_ = false;
    const int selected = view_.selected();
    const bool changed = source_.refresh();
    syncNewSince();
    if (changed) {
      view_.invalidatePrepared();
      view_.setSelected(std::min(selected, std::max(0, view_.count() - 1)));
    }
    // 已在书架 marks follow the new index.
    if (tab_ == Tab::Browse && !entries_.empty()) {
      for (auto& entry : entries_) {
        if (entry.flags & kEntryDir) continue;
        const bool indexed = source_.contains(reading::BookStatusStore::hashOf(entryPath(entry)));
        entry.flags = indexed ? (entry.flags | kEntryIndexed) : (entry.flags & ~kEntryIndexed);
      }
    }
    if (ok && source_.formatsChanged()) startScan();  // Grants changed while the worker walked.
    if (tab_ == Tab::Home) refreshHome();
    if (tab_ == Tab::Settings) layoutSettings();
    requestUpdate();
  } else if (scanning_ != scanner.busy()) {
    scanning_ = scanner.busy();
    requestUpdate();
  }
  if (visibleCovers_.poll(bobo::time::millis())) requestUpdate();
}

// Long jobs run on the pass after their toast was drawn (loop() holds the render lock).
void BoBoReadActivity::runJob() {
  if (job_ == Job::None || !busyDrawn_.load()) return;
  const Job job = job_;
  job_ = Job::None;
  busyDrawn_.store(false);
  if (job == Job::ClearCache) {
    const unsigned cleared = reading::clearLibraryLayoutCaches();
    char line[96];
    snprintf(line, sizeof(line), tr(STR_BOBOREAD_CLEARED_FMT), cleared);
    showMessage(tr(STR_BOBOREAD_CLEAR_CACHE), line);
  }
  requestUpdate();
}

void BoBoReadActivity::pageBy(const int delta) {
  if (tab_ == Tab::Library || (tab_ == Tab::Search && !searchQuery_.empty())) {
    if (view_.turnPage(delta)) {
      haptic_feedback::touchAction();
      requestUpdate();
    }
  } else if (tab_ == Tab::Browse || tab_ == Tab::Settings) {
    rowsTurnPage(delta);
  }
}

bool BoBoReadActivity::handleSwipe() {
  int sx = 0, sy = 0;
  const auto swipe = mappedInput.wasSwipe(sx, sy);
  if (swipe == MappedInputManager::SwipeDir::None) return false;
  const bool forward = swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Up;
  if (tab_ == Tab::Home) {
    // Up / down: the flow's screens. Left / right: only across 之前读过's cards.
    if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
      homeScreen(forward ? 1 : -1);
      return true;
    }
    for (int i = 0; i < homeHits_.count; ++i) {
      const auto& hit = homeHits_.hit[i];
      const bool card = hit.target == boboread::home::Target::Recent ||
                        hit.target == boboread::home::Target::RecentNext;
      if (card && sy >= hit.box.y && sy < hit.box.bottom()) {
        homeCarousel(forward ? 1 : -1);
        break;
      }
    }
    return true;
  }
  pageBy(forward ? 1 : -1);
  return true;
}

void BoBoReadActivity::loop() {
  const auto revision = apps::engines::catalogRevision();
  if (revision != engineRevision_ || RECENT_BOOKS.revision() != recentRevision_) {
    engineRevision_ = revision;
    recentRevision_ = RECENT_BOOKS.revision();
    if (source_.refresh()) {
      view_.invalidatePrepared();
      view_.setSelected(std::min(view_.selected(), std::max(0, view_.count() - 1)));
    }
    if (source_.formatsChanged()) startScan();
    if (tab_ == Tab::Home) refreshHome();
    if (tab_ == Tab::Browse) loadBrowse();
    requestUpdate();
    return;  // Never apply a queued tap to a different row after a grant change.
  }
  runJob();
  pollWorkers();
  if (job_ != Job::None) return;
  if (!pendingDetail_.empty()) {
    const std::string path = std::move(pendingDetail_);
    pendingDetail_.clear();
    openDetail(path);
    return;
  }
  using Button = MappedInputManager::Button;
  int x = 0, y = 0;
  if (mappedInput.wasScreenLongPress(x, y)) {
    if (y >= tabTop()) return;
    if (tab_ == Tab::Home) {
      homeLongPress(x, y);
    } else if (tab_ == Tab::Library) {
      libraryLongPress(x, y);
    } else if (tab_ == Tab::Search) {
      searchLongPress(x, y);
    } else if (tab_ == Tab::Browse) {
      const int row = rowAt(x, y);
      if (row >= 0 && rows_[row].kind == Row::Kind::Entry) {
        haptic_feedback::touchAction(true);
        browseMenu(rows_[row].index);
      }
    }
    return;
  }
  if (mappedInput.wasScreenTapped(x, y)) {
    if (y >= tabTop()) {
      // Only the capsule takes taps; the paper beside it does nothing.
      const int slot = layout::tabBar(renderer.getScreenWidth(), tabBottom(), kTabCount).at(x, y);
      if (slot < 0) return;
      haptic_feedback::touchAction();
      if (barTab(slot) == tab_) {
        // The current tab again: its first screen.
        if (tab_ == Tab::Library || tab_ == Tab::Search) {
          view_.setPage(0);
          requestUpdate();
        }
        return;
      }
      selectTab(barTab(slot));
      return;
    }
    if ((tab_ == Tab::Browse || tab_ == Tab::Settings) && boboread::hit(backRect_, x, y)) {
      haptic_feedback::touchAction();
      leave();
      return;
    }
    if (tab_ == Tab::Home) {
      homeTap(x, y);
      return;
    }
    if (tab_ == Tab::Library) {
      libraryTap(x, y);
      return;
    }
    if (tab_ == Tab::Search) {
      searchTap(x, y);
      return;
    }
    if (boboread::hit(pagerRect_, x, y)) {
      pageBy(x < pagerRect_.x + pagerRect_.width / 2 ? -1 : 1);
      return;
    }
    if (tab_ == Tab::Browse) {
      if (boboread::hit(pathUpRect_, x, y)) {
        haptic_feedback::touchAction();
        browseUp();
        return;
      }
      if (picking_ && boboread::hit(useFolderRect_, x, y)) {
        haptic_feedback::touchAction();
        useFolderAsLibrary(browseDir_);
        return;
      }
    }
    const int row = rowAt(x, y);
    if (row < 0) return;
    haptic_feedback::touchAction();
    rowSelected_ = row;
    if (rows_[row].kind == Row::Kind::Entry) browseActivate(rows_[row].index);
    if (rows_[row].kind == Row::Kind::Setting) settingActivate(static_cast<SettingRow>(rows_[row].index));
    return;
  }
  if (handleSwipe()) return;
  if (mappedInput.wasReleased(Button::Back)) {
    leave();
    return;
  }
  if (tab_ == Tab::Home) {
    homeButtons();
    return;
  }
  if (tab_ == Tab::Library) {
    libraryButtons();
    return;
  }
  if (tab_ == Tab::Search) {
    searchButtons();
    return;
  }
  // 浏览 / 设置: Left / Right page and switch tabs past either end.
  const bool left = mappedInput.wasReleased(Button::Left);
  const bool right = !left && mappedInput.wasReleased(Button::Right);
  if (left || right) {
    const int before = rowsPage_;
    rowsTurnPage(right ? 1 : -1);
    if (rowsPage_ == before) stepTab(right ? 1 : -1);
    return;
  }
  const bool up = mappedInput.wasReleased(Button::Up);
  const bool down = !up && mappedInput.wasReleased(Button::Down);
  if (mappedInput.hasTouch()) {
    if (up || down) rowsTurnPage(down ? 1 : -1);
    return;
  }
  if (up || down) {
    rowsStep(down ? 1 : -1);
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm) && rowSelected_ >= 0 && rowSelected_ < static_cast<int>(rows_.size())) {
    const Row& row = rows_[rowSelected_];
    const bool held = mappedInput.getHeldTime() >= kHoldMs;
    if (row.kind == Row::Kind::Entry) {
      if (held)
        browseMenu(row.index);
      else
        browseActivate(row.index);
    } else if (row.kind == Row::Kind::Setting) {
      settingActivate(static_cast<SettingRow>(row.index));
    }
  }
}

// The device's status strip (clock, battery) alone: the page draws its own title.
void BoBoReadActivity::drawStatus() {
  GUI.drawHeader(renderer,
                 Rect{0, UITheme::getInstance().getMetrics().topPadding, renderer.getScreenWidth(),
                      MainTabs::statusBarHeight},
                 nullptr, nullptr, false);
}

// A pushed page's head (浏览, 设置): the back button at the left of the title
// row, the large title after it and an aside (SMALL) on its baseline.
void BoBoReadActivity::drawHead(const char* title, const char* aside) {
  const int w = renderer.getScreenWidth();
  const auto row = layout::titleRow(w, flat::kStripBottom);
  namespace kit = layout::kit;
  // The disc's left edge on the margin; the whole slot (and the corner) is the target.
  const flat::Box back{row.row.x - (kit::kSlot - kit::kDisc) / 2, row.slot[0].y, kit::kSlot, kit::kSlot};
  flat::roundButton(renderer, back, flat::Round::Ring, nullptr, flat::Glyph::Back);
  backRect_ = Rect{0, flat::kStripBottom, back.right() + kit::kSlotGap / 2, back.bottom() - flat::kStripBottom};
  layout::TitleRow titled = row;
  titled.row.x = back.right() + kit::kSlotGap;
  titled.row.w = row.row.right() - titled.row.x;
  flat::largeTitle(renderer, boboread::titleFont(), titled, title ? title : "", aside ? aside : "", row.row.right());
}

// The floating capsule (UI.md C11): 主页 / 书库 / 搜索, each an icon over its
// name; the current one (or the tab a pushed page belongs to) in black.
void BoBoReadActivity::drawTabBar() {
  const freeink::Icon* icons[] = {&icon_home_30, &icon_library_30, &flat::searchIcon()};
  const char* labels[] = {tr(STR_BOBOREAD_MAIN), tr(STR_BOBOREAD_TAB_LIBRARY), tr(STR_WRUI_SEARCH)};
  static_assert(sizeof(icons) / sizeof(*icons) == kTabCount);
  flat::floatingTabBar(renderer, layout::tabBar(renderer.getScreenWidth(), tabBottom(), kTabCount), icons, labels,
                       barIndex());
}

// "‹ 1 / 2 ›" centered above the tab bar (浏览, 设置); nothing for a single page.
void BoBoReadActivity::drawPager(const int pages, const int page) {
  pagerRect_ = Rect{};
  if (pages <= 1) return;
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int w = renderer.getScreenWidth();
  const int top = pagerTop();
  char line[24];
  snprintf(line, sizeof(line), "%d / %d", page + 1, pages);
  const int tw = renderer.getTextWidth(SMALL_FONT_ID, line);
  renderer.drawText(SMALL_FONT_ID, (w - tw) / 2, chrome::textTop(renderer, SMALL_FONT_ID, top, boboread::kPagerH),
                    line);
  const int gap = ui::pick(22, 28);
  const int half = ui::pick(5, 6);
  const int cy = top + boboread::kPagerH / 2;
  if (page > 0) boboread::drawChevron(renderer, (w - tw) / 2 - gap, cy, half, boboread::Chevron::Left);
  if (page + 1 < pages) boboread::drawChevron(renderer, (w + tw) / 2 + gap, cy, half, boboread::Chevron::Right);
  pagerRect_ = Rect{side, top - ui::pick(6, 8), w - side * 2, boboread::kPagerH + ui::pick(12, 16)};
}

bool BoBoReadActivity::paintArt(const flat::Box& box, const int slot, const reading::ShelfItem& item) {
  if (box.w <= 0 || box.h <= 0 || !cache_.covers) return false;
  const auto& path = (item.flags & (reading::kShelfPlainText | reading::kShelfEngineFile | reading::kShelfFolder))
                         ? item.coverBmpPath
                         : visibleCovers_.resolve(slot, item.path, box.w, box.h);
  if (path.empty()) return false;
  return cache_.covers->paint({static_cast<int16_t>(box.x), static_cast<int16_t>(box.y), static_cast<int16_t>(box.w),
                               static_cast<int16_t>(box.h)},
                              static_cast<size_t>(slot), path, /*fillSlot=*/true, /*spine=*/false, /*frame=*/false,
                              /*placeholder=*/false);
}

void BoBoReadActivity::render(RenderLock&&) {
  visibleCovers_.beginFrame();
  if (cache_.covers) cache_.covers->prepare();
  renderer.clearScreen();
  drawStatus();
  pathUpRect_ = useFolderRect_ = pagerRect_ = Rect{};
  settingsRect_ = goalRect_ = backRect_ = Rect{};
  libraryHits_ = BoBoLibraryUi::Hits{};
  searchHits_ = boboread::BoBoSearchUi::Hits{};
  switch (tab_) {
    case Tab::Home:
      drawHome();
      break;
    case Tab::Library:
      drawLibrary();
      break;
    case Tab::Browse:
      drawBrowse();
      break;
    case Tab::Settings:
      drawSettings();
      break;
    case Tab::Search:
      drawSearch();
      break;
  }
  drawTabBar();
  if (!mappedInput.hasTouch()) {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  if (job_ != Job::None) {
    GUI.drawPopup(renderer, tr(STR_BOBOREAD_CLEAR_CACHE));
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    busyDrawn_.store(true);
    return;
  }
  // One refresh per input: FAST, but HALF on a new page and after every
  // kFastPerHalf FAST ones (solid buttons and covers leave ghosts under FAST).
  const bool half = halfNext_.exchange(false) || fastCount_ >= kFastPerHalf;
  fastCount_ = half ? 0 : fastCount_ + 1;
  renderer.displayBuffer(half ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

// --- 书库 -----------------------------------------------------------------------------

bool BoBoReadActivity::listView() const { return SETTINGS.boboReadView == 1; }

void BoBoReadActivity::updateLayout() {
  const auto L = tab_ == Tab::Search ? boboread::BoBoSearchUi::geometry(renderer, tabTop())
                                     : BoBoLibraryUi::geometry(renderer, !listView(), tabTop());
  static_assert(BoBoLibraryUi::kMaxItems <= HomeCoverCache::MAX_COVERS);
  static_assert(kRecentSlot + static_cast<int>(LocalShelfSource::kRecentMax) <= HomeCoverCache::MAX_COVERS);
  ui::ShelfGridGeometry layout;
  layout.columns = L.columns;
  layout.rows = std::max(1, L.perPage / std::max(1, L.columns));
  layout.itemsPerPage = L.perPage;
  layout.coverWidth = L.thumbW;
  layout.coverHeight = L.thumbH;
  layout.top = L.listY;
  view_.setLayout(layout);
}

void BoBoReadActivity::setFilter(const int filter) {
  source_.setFilter(static_cast<LocalShelfSource::Filter>(std::clamp(filter, 0, kFilterCount - 1)));
  view_.reset();
  requestUpdate();
}

// The sort orders; from 书库's 排序 button also its filters after them (显示全部, 只看在读 ...).
void BoBoReadActivity::chooseSort(const bool filters) {
  std::vector<std::string> options;
  options.reserve(4 + std::size(kMenuFilters));
  for (const StrId id : kSortLabels) options.emplace_back(I18N.get(id));
  if (filters) {
    char line[48];
    for (size_t i = 0; i < std::size(kMenuFilters); ++i) {
      if (kMenuFilters[i] == LocalShelfSource::Filter::All)
        snprintf(line, sizeof(line), "%s", tr(STR_BOBOREAD_SHOW_ALL));
      else
        snprintf(line, sizeof(line), tr(STR_BOBOREAD_SHOW_ONLY_FMT), I18N.get(kFilterLabels[i]));
      options.emplace_back(line);
    }
  }
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_BOBOREAD_SORT_PICK), "",
                                                std::move(options), static_cast<int>(source_.sort()));
  if (!menu) return;
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int action = std::get<MenuResult>(result.data).action;
    RenderLock lock;
    if (action >= CrossPointSettings::BOBOREAD_SORT_COUNT) {
      const int filter = action - CrossPointSettings::BOBOREAD_SORT_COUNT;
      if (filter < static_cast<int>(std::size(kMenuFilters))) setFilter(static_cast<int>(kMenuFilters[filter]));
      return;
    }
    if (action < 0) return;
    SETTINGS.boboReadSort = static_cast<uint8_t>(action);
    SETTINGS.saveToFile();
    source_.setSort(static_cast<LocalShelfSource::Sort>(action));
    view_.reset();
    if (tab_ == Tab::Settings) layoutSettings();
  });
}

void BoBoReadActivity::syncNewSince() {
  if (!source_.hasIndex()) return;
  const uint16_t next = source_.nextFirstSeen();
  uint16_t since = static_cast<uint16_t>(SETTINGS.boboReadNewLo | (SETTINGS.boboReadNewHi << 8));
  // First index seen (0xFFFF), or an index built afresh behind the mark: what is there now is not new.
  if (since == 0xFFFF || since > next) {
    since = next;
    SETTINGS.boboReadNewLo = static_cast<uint8_t>(since & 0xFF);
    SETTINGS.boboReadNewHi = static_cast<uint8_t>(since >> 8);
    SETTINGS.saveToFile();
  }
  if (source_.newSince() != since) {
    source_.setNewSince(since);
    view_.invalidatePrepared();
  }
}

void BoBoReadActivity::toggleView() {
  SETTINGS.boboReadView = listView() ? 0 : 1;
  SETTINGS.saveToFile();
  const int selected = view_.selected();
  updateLayout();
  view_.setSelected(selected);
  view_.invalidatePrepared();
  cache_.coverPage = -1;
  requestUpdate();
}

void BoBoReadActivity::markBook(const std::string& path, const uint32_t size, const bool finished) {
  auto& store = reading::BookStatusStore::instance();
  store.setMark(reading::BookStatusStore::hashOf(path), size,
                finished ? reading::ReadState::Finished : reading::ReadState::Unread);
  store.save();
  source_.refresh();
  view_.invalidatePrepared();
  view_.setSelected(std::min(view_.selected(), std::max(0, view_.count() - 1)));
}

// A book of 书库's page (or of 搜索's results): leaving the reader comes back to it.
void BoBoReadActivity::libraryItemAt(const int index) {
  if (index < 0 || index >= view_.count()) return;
  s_memory.tab = tab_ == Tab::Search ? Tab::Search : Tab::Library;
  s_memory.resume = true;
  s_memory.librarySelected = index;
  s_memory.filter = tab_ == Tab::Search ? libraryFilter_ : static_cast<int>(source_.filter());
  s_memory.searchQuery = searchQuery_;
  source_.open(static_cast<size_t>(index), renderer, mappedInput);
}

// Leaving the reader comes back to this tab (onExit records it).
void BoBoReadActivity::openBook(const std::string& path, const std::string& engine) {
  if (path.empty()) return;
  s_memory.resume = true;
  reading::openLocalBook(path, engine);
}

void BoBoReadActivity::libraryMenu(const int index) {
  const reading::ShelfItem* book = source_.item(static_cast<size_t>(index));
  if (!book) return;
  view_.setSelected(index);
  const std::string path = book->path;
  const bool finished = source_.stateAt(static_cast<size_t>(index)) == reading::ReadState::Finished;
  // API 8: 打开方式 when an installed reading engine takes this format.
  const bool openWith = apps::engines::hasEngineForFile(path);
  std::vector<std::string> options;
  options.reserve(4);
  options.emplace_back(tr(STR_BOBOREAD_DETAILS));
  options.emplace_back(finished ? tr(STR_BOBOREAD_MARK_UNREAD) : tr(STR_BOBOREAD_MARK_FINISHED));
  options.emplace_back(tr(STR_BOBOREAD_DELETE));
  if (openWith) options.emplace_back(tr(STR_ENGINE_OPEN_WITH));
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, book->title.c_str(), "", std::move(options), 0);
  if (!menu) return;
  startActivityForResult(std::move(menu), [this, path, finished](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int action = std::get<MenuResult>(result.data).action;
    if (action == 3) {
      activityManager.goToReader(path, true, apps::engines::kOpenWith);
      return;
    }
    RenderLock lock;
    if (action == 0) {
      openDetail(path);
    } else if (action == 1) {
      LocalShelfSource::BookInfo info;
      LocalShelfSource::describe(path, info);
      markBook(path, info.fileSize, !finished);
    } else if (action == 2) {
      confirmDelete(path);
    }
  });
}

// 书库's search: the 搜索 tab with the keyboard up.
void BoBoReadActivity::librarySearch() {
  selectTab(Tab::Search);
  searchEdit();
}

// "…": the view (covers or list), 浏览 TF 卡, a rescan and BoBo阅读's 设置.
void BoBoReadActivity::libraryMore() {
  std::vector<std::string> options;
  options.reserve(4);
  options.emplace_back(std::string(tr(STR_BOBOREAD_VIEW)) + " · " +
                       (listView() ? tr(STR_BOBOREAD_VIEW_LIST) : tr(STR_BOBOREAD_VIEW_GRID)));
  options.emplace_back(tr(STR_BOBOREAD_ADD_BROWSE));
  options.emplace_back(tr(STR_BOBOREAD_RESCAN_LIBRARY));
  options.emplace_back(tr(STR_BOBOREAD_TAB_SETTINGS));
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_TOOL_MORE), "", std::move(options), 0);
  if (!menu) return;
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int action = std::get<MenuResult>(result.data).action;
    RenderLock lock;
    if (action == 0) toggleView();
    if (action == 1) selectTab(Tab::Browse);
    if (action == 2) startScan();
    if (action == 3) selectTab(Tab::Settings);
  });
}

void BoBoReadActivity::confirmDelete(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  auto confirm = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_BOBOREAD_DELETE_CONFIRM), name);
  if (!confirm) return;
  startActivityForResult(std::move(confirm), [this, path](const ActivityResult& result) {
    if (result.isCancelled) return;
    RenderLock lock;
    if (!reading::deleteBook(path)) return;
    source_.forget(path);
    source_.refresh();
    view_.invalidatePrepared();
    view_.setSelected(std::min(view_.selected(), std::max(0, view_.count() - 1)));
    if (tab_ == Tab::Browse) loadBrowse();
    startScan();
  });
}

void BoBoReadActivity::libraryTap(const int x, const int y) {
  const auto& h = libraryHits_;
  if (h.sort.contains(x, y)) {
    haptic_feedback::touchAction();
    chooseSort(true);
    return;
  }
  if (h.more.contains(x, y)) {
    haptic_feedback::touchAction();
    libraryMore();
    return;
  }
  if (h.pager.contains(x, y)) {
    pageBy(x < h.pager.x + h.pager.w / 2 ? -1 : 1);
    return;
  }
  const int first = view_.page() * view_.perPage();
  // A cover's "…" first: its target reaches into the cover's corner.
  for (int i = 0; i < BoBoLibraryUi::kMaxItems; ++i) {
    if (!h.itemMore[i].contains(x, y)) continue;
    haptic_feedback::touchAction(true);
    libraryMenu(first + i);
    return;
  }
  for (int i = 0; i < BoBoLibraryUi::kMaxItems; ++i) {
    if (!h.items[i].contains(x, y)) continue;
    haptic_feedback::touchAction();
    view_.setSelected(first + i);
    libraryItemAt(first + i);
    return;
  }
}

void BoBoReadActivity::libraryLongPress(const int x, const int y) {
  const int first = view_.page() * view_.perPage();
  for (int i = 0; i < BoBoLibraryUi::kMaxItems; ++i) {
    if (!libraryHits_.items[i].contains(x, y)) continue;
    haptic_feedback::touchAction(true);
    libraryMenu(first + i);
    return;
  }
}

void BoBoReadActivity::libraryButtons() {
  using Button = MappedInputManager::Button;
  const int total = view_.count();
  // The title row's 排序 / "…" (button boards): Up from the first row reaches them.
  if (libraryHead_ != 0) {
    if (mappedInput.wasReleased(Button::Confirm)) {
      if (libraryHead_ == 1)
        chooseSort(true);
      else
        libraryMore();
      return;
    }
    if (mappedInput.wasReleased(Button::Left)) {
      if (libraryHead_ == 2)
        libraryHead_ = 1;
      else
        stepTab(-1);
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(Button::Right)) {
      if (libraryHead_ == 1)
        libraryHead_ = 2;
      else
        stepTab(1);
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(Button::Down)) {
      libraryHead_ = 0;
      requestUpdate();
    }
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm)) {
    if (view_.selected() < 0 || view_.selected() >= total) return;
    if (mappedInput.getHeldTime() >= kHoldMs)
      libraryMenu(view_.selected());
    else
      libraryItemAt(view_.selected());
    return;
  }
  // Left / Right page; past either end they switch tabs.
  if (mappedInput.wasReleased(Button::Right)) {
    if (!view_.turnPage(1))
      stepTab(1);
    else
      requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(Button::Left)) {
    if (!view_.turnPage(-1))
      stepTab(-1);
    else
      requestUpdate();
    return;
  }
  const bool up = mappedInput.wasReleased(Button::Up);
  const bool down = !up && mappedInput.wasReleased(Button::Down);
  if (!up && !down) return;
  if (mappedInput.hasTouch()) {
    if (view_.turnPage(down ? 1 : -1)) requestUpdate();
    return;
  }
  // Up from the page's first row: the title row's buttons.
  const int columns = std::max(1, view_.layout().columns);
  if (up && (total == 0 || view_.selected() - view_.page() * view_.perPage() < columns)) {
    libraryHead_ = 2;
    requestUpdate();
    return;
  }
  if (total > 0) {
    view_.step(down ? 1 : -1);
    requestUpdate();
  }
}

// "35% · 今天", "已读完 · 11月3日", "未读"; comics say 漫画 instead of a date.
void BoBoReadActivity::bookStatus(const reading::ShelfItem& item, const size_t index, char* out,
                                  const size_t size) const {
  const reading::ReadState state = source_.stateAt(index);
  const bool comic = source_.isComic(index);
  char when[32] = "";
  if (comic) {
    snprintf(when, sizeof(when), "%s", tr(STR_BOBOREAD_FILTER_COMIC));
  } else if (state == reading::ReadState::Finished) {
    int month = 0, day = 0;
    if (boboread::localMonthDay(item.lastReadAt, month, day))
      snprintf(when, sizeof(when), tr(STR_BOBOREAD_MONTH_DAY_FMT), month, day);
  } else if (state == reading::ReadState::Reading) {
    relativeDay(item.lastReadAt, when, sizeof(when));
  }
  char head[32];
  if (state == reading::ReadState::Finished)
    snprintf(head, sizeof(head), "%s", tr(STR_BOBOREAD_FINISHED));
  else if (state == reading::ReadState::Reading && item.progressPerMille)
    snprintf(head, sizeof(head), "%d%%", percentOf(item.progressPerMille));
  else if (state == reading::ReadState::Reading)
    snprintf(head, sizeof(head), "%s", tr(STR_BOBOREAD_FILTER_READING));
  else
    snprintf(head, sizeof(head), "%s", tr(STR_BOBOREAD_UNREAD));
  if (*when)
    snprintf(out, size, "%s · %s", head, when);
  else
    snprintf(out, size, "%s", head);
}

void BoBoReadActivity::drawLibrary() {
  BoBoLibraryUi::Page page;
  page.titleFont = boboread::titleFont();
  page.heading = tr(STR_BOBOREAD_TAB_LIBRARY);
  page.newLabel = tr(STR_BOBOREAD_NEW);
  // "14 本", or with a filter on "3 本 · 在读" (the books it shows).
  char count[64] = "";
  if (source_.hasIndex()) {
    const auto filter = source_.filter();
    const unsigned shown = filter == LocalShelfSource::Filter::All ? source_.bookCount() : view_.count();
    snprintf(count, sizeof(count), tr(STR_BOBOREAD_BOOKS_FMT), shown);
    for (size_t i = 1; i < std::size(kMenuFilters); ++i) {
      if (kMenuFilters[i] != filter) continue;
      const size_t used = strlen(count);
      snprintf(count + used, sizeof(count) - used, " · %s", I18N.get(kFilterLabels[i]));
    }
  }
  page.count = scanning_ && !source_.hasIndex() ? tr(STR_BOBOREAD_SCANNING) : count;
  if (!mappedInput.hasTouch() && libraryHead_ != 0)
    page.focus = libraryHead_ == 1 ? BoBoLibraryUi::kFocusSort : BoBoLibraryUi::kFocusMore;
  page.grid = !listView();
  page.tabTop = tabTop();
  page.user = this;
  page.paintCover = [](void* user, const flat::Box& box, const int i) {
    auto& self = *static_cast<BoBoReadActivity*>(user);
    const size_t index = static_cast<size_t>(self.view_.page()) * self.view_.perPage() + i;
    const reading::ShelfItem* item = self.source_.item(index);
    return item && self.paintArt(box, i, *item);
  };
  const bool hasBooks = source_.hasIndex() && source_.bookCount() > 0;
  // Strings of the visible rows, alive until draw() returns (heap: the render stack stays small).
  std::vector<std::string> text;
  char pageLabel[24] = "";
  if (!hasBooks) {
    const bool busy = scanning_ || (!source_.hasIndex() && reading::LibraryScanner::instance().busy());
    page.message = busy ? tr(STR_BOBOREAD_SCANNING) : tr(STR_BOBOREAD_EMPTY_TITLE);
    page.messageHint = busy ? nullptr : tr(STR_BOBOREAD_EMPTY_HINT);
  } else if (view_.count() == 0) {
    page.message = tr(STR_BOBOREAD_FILTER_EMPTY);
  } else {
    const int per = std::min(view_.perPage(), BoBoLibraryUi::kMaxItems);
    const size_t first = static_cast<size_t>(view_.page()) * view_.perPage();
    const auto titleAt = [](const void* context, const uint32_t slot) -> const char* {
      const auto* self = static_cast<const BoBoReadActivity*>(context);
      const reading::ShelfItem* item =
          self->source_.item(static_cast<size_t>(self->view_.page()) * self->view_.perPage() + slot);
      return item ? item->title.c_str() : nullptr;
    };
    renderer.prewarmFallbackText(UI_10_FONT_ID, titleAt, this, per, EpdFontFamily::REGULAR);
    text.reserve(per * 4);
    int n = 0;
    for (; n < per; ++n) {
      const size_t index = first + n;
      const reading::ShelfItem* item = index < source_.count() ? source_.item(index) : nullptr;
      if (!item) break;
      char status[96];
      bookStatus(*item, index, status, sizeof(status));
      text.emplace_back(item->title.empty() ? tr(STR_RSTAT_UNTITLED) : item->title.c_str());
      text.emplace_back(item->author.c_str());
      text.emplace_back(status);
      // Under a cover: "35%", 未读 or 读完 (C10).
      const reading::ReadState state = source_.stateAt(index);
      char caption[24];
      if (state == reading::ReadState::Finished)
        snprintf(caption, sizeof(caption), "%s", tr(STR_BOBOREAD_FILTER_FINISHED));
      else if (item->progressPerMille > 0)
        snprintf(caption, sizeof(caption), "%d%%", percentOf(item->progressPerMille));
      else
        snprintf(caption, sizeof(caption), "%s", tr(STR_BOBOREAD_UNREAD));
      text.emplace_back(caption);
      page.rows[n].isNew = (item->flags & reading::kShelfNew) != 0;
    }
    for (int i = 0; i < n; ++i) {
      page.rows[i].title = text[i * 4].c_str();
      page.rows[i].author = text[i * 4 + 1].c_str();
      page.rows[i].status = text[i * 4 + 2].c_str();
      page.rows[i].caption = text[i * 4 + 3].c_str();
    }
    page.items = n;
    const int selected = view_.selected() - static_cast<int>(first);
    if (!mappedInput.hasTouch() && libraryHead_ == 0) page.focus = selected >= 0 && selected < n ? selected : -1;
    if (view_.pageCount() > 1) {
      snprintf(pageLabel, sizeof(pageLabel), "%d / %d", view_.page() + 1, view_.pageCount());
      page.pageLabel = pageLabel;
      page.hasPrev = view_.page() > 0;
      page.hasNext = view_.page() + 1 < view_.pageCount();
    }
  }
  libraryHits_ = BoBoLibraryUi::draw(renderer, page);
}

// --- row lists ------------------------------------------------------------------------

int BoBoReadActivity::rowsTop(const Tab tab) const {
  return tab == Tab::Browse ? contentTop() + ui::pick(50, 62) : contentTop() + ui::pick(4, 5);
}

void BoBoReadActivity::paginate(const int band) {
  // Pages end on a whole row; a section heading keeps its first row with it.
  pageStart_.assign(1, 0);
  int y = 0;
  for (size_t i = 0; i < rows_.size(); ++i) {
    Row& row = rows_[i];
    const bool heading = row.kind == Row::Kind::Section;
    const int need = row.height + (heading && i + 1 < rows_.size() ? rows_[i + 1].height : 0);
    if (y > 0 && y + need > band) {
      pageStart_.push_back(static_cast<int>(i));
      y = 0;
    }
    row.y = static_cast<int16_t>(y);
    y += row.height;
  }
  rowsPage_ = std::clamp(rowsPage_, 0, static_cast<int>(pageStart_.size()) - 1);
  if (rowSelected_ >= static_cast<int>(rows_.size())) rowSelected_ = -1;
}

int BoBoReadActivity::rowsPageEnd() const {
  return rowsPage_ + 1 < static_cast<int>(pageStart_.size()) ? pageStart_[rowsPage_ + 1]
                                                              : static_cast<int>(rows_.size());
}

int BoBoReadActivity::rowAt(const int x, const int y) const {
  (void)x;
  const int top = rowsTop(tab_);
  for (int i = pageStart_[rowsPage_]; i < rowsPageEnd(); ++i) {
    const Row& row = rows_[i];
    if (y >= top + row.y && y < top + row.y + row.height)
      return row.kind == Row::Kind::Section || row.kind == Row::Kind::Note ? -1 : i;
  }
  return -1;
}

void BoBoReadActivity::rowsStep(const int direction) {
  const int count = static_cast<int>(rows_.size());
  int next = rowSelected_ < 0 ? (direction > 0 ? pageStart_[rowsPage_] - 1 : rowsPageEnd()) : rowSelected_;
  do {
    next += direction;
  } while (next >= 0 && next < count &&
           (rows_[next].kind == Row::Kind::Section || rows_[next].kind == Row::Kind::Note));
  if (next < 0 || next >= count) return;
  rowSelected_ = next;
  for (int p = static_cast<int>(pageStart_.size()) - 1; p >= 0; --p) {
    if (pageStart_[p] <= rowSelected_) {
      rowsPage_ = p;
      break;
    }
  }
  requestUpdate();
}

void BoBoReadActivity::rowsTurnPage(const int delta) {
  const int page = std::clamp(rowsPage_ + delta, 0, static_cast<int>(pageStart_.size()) - 1);
  if (page == rowsPage_) return;
  rowsPage_ = page;
  if (!mappedInput.hasTouch()) {
    rowSelected_ = -1;
    rowsStep(1);
  }
  haptic_feedback::touchAction();
  requestUpdate();
}

// A section's name at the foot of its band ("阅读", "书架"), in the body face, set heavy.
void BoBoReadActivity::drawSection(const char* label, const int top, const int height) {
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int y = top + height - renderer.getLineHeight(UI_10_FONT_ID) - ui::pick(4, 5);
  renderer.drawText(UI_10_FONT_ID, side, y, label);
  renderer.drawText(UI_10_FONT_ID, side + 1, y, label);
}
