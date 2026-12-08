// 主页 (UI.md 5.1): the local library and 阅读统计 -> BoBoHomeUi. Input stays on
// the activity's loop; drawing a page never scans the card, generates an image
// or starts a transfer. The hero's chapter and pace, the goal's week and
// streaks and this year's books are read once per refresh, not per paint.
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iterator>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "BoBoHomeUi.h"
#include "BoBoReadActivity.h"
#include "BoBoReadUi.h"
#include "BoBoTitleFont.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "RecentBooksStore.h"
#include "activities/apps/ReadingStatsActivity.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "apps/AppEngines.h"
#include "reading/BookStatusStore.h"
#include "reading/ChoiceActivity.h"
#include "reading/ReadingStats.h"
#include "util/BookProgress.h"
#include "util/TimeUtils.h"

namespace {
using boboread::BoBoHomeUi;
using boboread::home::Target;
using reading::LocalShelfSource;
namespace goal = boboread::goal;
namespace home = boboread::home;
constexpr unsigned long kHoldMs = 700;

// Minutes left at the pace this book was read so far (阅读统计's time for it
// over its progress); -1 without enough to go on: no guessed reading speed.
int minutesLeft(const reading::ShelfItem& book) {
  const int permille = static_cast<int>(std::min<uint32_t>(book.progressPerMille, 1000));
  if (permille < 50 || permille >= 1000 || book.title.empty()) return -1;
  auto detail = makeUniqueNoThrow<readingstats::Detail>();
  if (!detail || !readingstats::detail(*detail)) return -1;
  const char* title = book.title.c_str();
  const int rows = std::min(detail->bookCount, readingstats::kTopBooks);
  for (int i = 0; i < rows; ++i) {
    const auto& row = detail->books[i];
    const size_t n = strnlen(row.title, sizeof(row.title));
    // Stored titles are cut on a character boundary near the field's size.
    if (n == 0 || strncmp(row.title, title, n) != 0 || (title[n] != '\0' && n < sizeof(row.title) - 4)) continue;
    if (row.seconds < 600) return -1;
    return static_cast<int>(static_cast<uint64_t>(row.seconds) * (1000 - permille) / permille / 60);
  }
  return -1;
}

// UTC of this local year's first second; 0 while the clock is not trusted.
uint32_t yearStartUtc() {
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  std::tm local{};
  if (!now || !TimeUtils::getLocalDateTime(now, local)) return 0;
  const uint32_t into = static_cast<uint32_t>(local.tm_yday) * 86400u + static_cast<uint32_t>(local.tm_hour) * 3600u +
                        static_cast<uint32_t>(local.tm_min) * 60u + static_cast<uint32_t>(local.tm_sec);
  return now > into ? now - into : 0;
}

int percentOf(const uint32_t permille) {
  const int p = static_cast<int>(std::min<uint32_t>(permille, 1000));
  return p > 0 ? std::max(1, (p + 5) / 10) : 0;
}

void openBookAt(BoBoReadActivity* self, const std::string& path, void (BoBoReadActivity::*open)(const std::string&,
                                                                                                const std::string&)) {
  const auto* recent = RECENT_BOOKS.find(path);
  (self->*open)(path, recent ? recent->app : std::string());
}
}  // namespace

void BoBoReadActivity::refreshHome() {
  // Reading time counts only while an account is signed in and the clock is trusted (D6).
  const auto stats = readingstats::summary();
  home_ = HomeStats{};
  home_.signedIn = stats.signedIn;
  home_.clockValid = stats.clockValid;
  home_.today = stats.today;
  home_.week = stats.week;
  home_.total = stats.total;
  const uint32_t goalSeconds = goal::minutesOf(SETTINGS.readingGoalMinutes) * 60u;
  if (stats.signedIn && stats.clockValid) {
    const int32_t day = readingstats::today();
    if (day != readingstats::kNoDay) {
      const auto seconds = [](const int32_t d) { return readingstats::daySeconds(d); };
      goal::week(day, readingstats::weekdayMon0(day), goalSeconds, seconds, home_.week7);
      goal::streaks(day, goalSeconds, seconds, home_.streak, home_.best);
    }
  }
  if (const auto* hero = source_.hero()) {
    BookPosition position;
    if (!(hero->flags & reading::kShelfEngineFile) && loadBookPosition(hero->path, position))
      home_.chapter = position.chapter;
    if (stats.signedIn) home_.left = minutesLeft(*hero);
  }
  home_.yearFinished = source_.finishedSince(yearStartUtc(), yearBooks_, home::kYearSlots);
  homeCarousel_ = std::clamp(homeCarousel_, 0, std::max(0, static_cast<int>(source_.recent().size()) - 1));
}

// --- actions ----------------------------------------------------------------------

void BoBoReadActivity::homeActivate(const Target target, const int index, const bool details) {
  if (mappedInput.hasTouch()) haptic_feedback::touchAction(details);
  const auto& recent = source_.recent();
  const reading::ShelfItem* hero = source_.hero();
  switch (target) {
    case Target::Settings:
      selectTab(Tab::Settings);
      return;
    case Target::GoalRing:
    case Target::Goal:
      chooseDailyGoal();
      return;
    case Target::Hero:
    case Target::Pill:
      if (!hero) {
        selectTab(Tab::Library);
      } else if (details) {
        bookMenu(hero->path, hero->title.c_str());
      } else {
        openBookAt(this, hero->path, &BoBoReadActivity::openBook);
      }
      return;
    case Target::HeroMore:
      if (hero) bookMenu(hero->path, hero->title.c_str());
      return;
    case Target::Shelf:
      selectTab(Tab::Library);
      return;
    case Target::RecentHeading:
      // 书库 with the books read lately first (this session; 设置 keeps the saved order).
      source_.setSort(LocalShelfSource::Sort::Recent);
      selectTab(Tab::Library);
      return;
    case Target::Recent:
    case Target::RecentMore:
      if (index < 0 || index >= static_cast<int>(recent.size())) return;
      if (details || target == Target::RecentMore)
        bookMenu(recent[index].path, recent[index].title.c_str());
      else
        openBookAt(this, recent[index].path, &BoBoReadActivity::openBook);
      return;
    case Target::RecentNext:
      homeCarousel(index - homeCarousel_);
      return;
    case Target::SignIn:
      signIn();
      return;
    case Target::Streak:
    case Target::Week:
      openStats();
      return;
    case Target::Year:
      if (index >= 0 && index < static_cast<int>(yearBooks_.size())) openDetail(yearBooks_[index].path);
      return;
    case Target::YearGoal:
      chooseYearGoal();
      return;
    case Target::EmptyWifi:
      activityManager.goToFileTransfer();
      return;
    case Target::EmptyUsb:
      if constexpr (boboread::kHasUsbDrive) activityManager.goToUsbDrive();
      return;
    case Target::EmptyBrowse:
      selectTab(Tab::Browse);
      return;
    case Target::None:
      return;
  }
}

bool BoBoReadActivity::homeScreen(const int delta) {
  const int next = std::clamp(homeScreen_ + delta, 0, std::max(0, homeHits_.screens - 1));
  if (next == homeScreen_) return false;
  homeScreen_ = next;
  // The button cursor: the new screen's first content (past the title row's two buttons) or its last target.
  homeSelected_ = 2;
  homeFocusLast_ = delta < 0;
  homeFocusResolve_ = true;
  if (mappedInput.hasTouch()) haptic_feedback::touchAction();
  requestUpdate();
  return true;
}

bool BoBoReadActivity::homeCarousel(const int delta) {
  const int count = static_cast<int>(source_.recent().size());
  const int next = std::clamp(homeCarousel_ + delta, 0, std::max(0, count - 1));
  if (next == homeCarousel_) return false;
  homeCarousel_ = next;
  if (mappedInput.hasTouch()) haptic_feedback::touchAction();
  requestUpdate();
  return true;
}

// The "…" menu of a 主页 card: 详情, 标记读完 / 未读, 删除 and, when an
// installed engine takes the format, 打开方式.
void BoBoReadActivity::bookMenu(const std::string& path, const std::string& title) {
  LocalShelfSource::BookInfo info;
  LocalShelfSource::describe(path, info);
  const bool finished = info.state == reading::ReadState::Finished;
  const bool openWith = apps::engines::hasEngineForFile(path);
  std::vector<std::string> options;
  options.reserve(4);
  options.emplace_back(tr(STR_BOBOREAD_DETAILS));
  options.emplace_back(finished ? tr(STR_BOBOREAD_MARK_UNREAD) : tr(STR_BOBOREAD_MARK_FINISHED));
  options.emplace_back(tr(STR_BOBOREAD_DELETE));
  if (openWith) options.emplace_back(tr(STR_ENGINE_OPEN_WITH));
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, title.c_str(), "", std::move(options), 0);
  if (!menu) return;
  const uint32_t size = info.fileSize;
  startActivityForResult(std::move(menu), [this, path, finished, size](const ActivityResult& result) {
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
      markBook(path, size, !finished);
      refreshHome();
    } else if (action == 2) {
      confirmDelete(path);
    }
  });
}

void BoBoReadActivity::chooseDailyGoal() {
  std::vector<std::string> options;
  options.reserve(std::size(goal::kMinuteOptions));
  char line[32];
  for (const uint8_t minutes : goal::kMinuteOptions) {
    snprintf(line, sizeof(line), tr(STR_BOBOREAD_MINUTES_FMT), static_cast<int>(minutes));
    options.emplace_back(line);
  }
  const int current = goal::indexOf(goal::kMinuteOptions, goal::minutesOf(SETTINGS.readingGoalMinutes));
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_BOBOREAD_DAILY_GOAL), "",
                                                std::move(options), std::max(0, current));
  if (!menu) return;
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int action = std::get<MenuResult>(result.data).action;
    if (action < 0 || action >= static_cast<int>(std::size(goal::kMinuteOptions))) return;
    RenderLock lock;
    SETTINGS.readingGoalMinutes = goal::kMinuteOptions[action];
    SETTINGS.saveToFile();
    refreshHome();
    if (tab_ == Tab::Settings) layoutSettings();
  });
}

void BoBoReadActivity::chooseYearGoal() {
  std::vector<std::string> options;
  options.reserve(std::size(goal::kYearOptions));
  char line[32];
  for (const uint8_t books : goal::kYearOptions) {
    snprintf(line, sizeof(line), tr(STR_BOBOREAD_BOOKS_FMT), static_cast<unsigned>(books));
    options.emplace_back(line);
  }
  const int current = goal::indexOf(goal::kYearOptions, goal::yearOf(SETTINGS.yearlyBookGoal));
  auto menu = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_BOBOREAD_YEARLY_GOAL), "",
                                                std::move(options), std::max(0, current));
  if (!menu) return;
  startActivityForResult(std::move(menu), [this](const ActivityResult& result) {
    if (result.isCancelled || !std::holds_alternative<MenuResult>(result.data)) return;
    const int action = std::get<MenuResult>(result.data).action;
    if (action < 0 || action >= static_cast<int>(std::size(goal::kYearOptions))) return;
    RenderLock lock;
    SETTINGS.yearlyBookGoal = goal::kYearOptions[action];
    SETTINGS.saveToFile();
    if (tab_ == Tab::Settings) layoutSettings();
  });
}

void BoBoReadActivity::openStats() {
  auto page = makeUniqueNoThrow<ReadingStatsActivity>(renderer, mappedInput);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    RenderLock lock;
    refreshHome();
  });
}

void BoBoReadActivity::signIn() {
  auto page = makeUniqueNoThrow<BoBoAccountActivity>(renderer, mappedInput);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    RenderLock lock;
    refreshHome();
  });
}

// --- input ------------------------------------------------------------------------

void BoBoReadActivity::homeTap(const int x, const int y) {
  const int i = homeHits_.at(x, y);
  if (i < 0) return;
  const home::Hit hit = homeHits_.hit[i];
  homeActivate(hit.target, hit.index, false);
}

void BoBoReadActivity::homeLongPress(const int x, const int y) {
  const int i = homeHits_.at(x, y);
  if (i < 0) return;
  const home::Hit hit = homeHits_.hit[i];
  if (hit.target == Target::Hero || hit.target == Target::Recent || hit.target == Target::Year)
    homeActivate(hit.target, hit.index, true);
}

void BoBoReadActivity::homeButtons() {
  using Button = MappedInputManager::Button;
  const bool cursor = !mappedInput.hasTouch();
  const int count = homeHits_.count;
  const bool valid = cursor && homeSelected_ >= 0 && homeSelected_ < count;
  const Target focus = valid ? homeHits_.hit[homeSelected_].target : Target::None;
  const bool inStrip = focus == Target::Recent || focus == Target::RecentMore || focus == Target::RecentNext;
  const bool left = mappedInput.wasReleased(Button::Left);
  const bool right = !left && mappedInput.wasReleased(Button::Right);
  if (left || right) {
    // In 之前读过 Left / Right turn the cards (the cursor stays on the first one); elsewhere they switch tabs.
    if (inStrip && homeCarousel(right ? 1 : -1)) {
      homeFocusResolve_ = true;
      homeFocusLast_ = false;
      homeFocusTarget_ = Target::Recent;
      return;
    }
    stepTab(right ? 1 : -1);
    return;
  }
  const bool up = mappedInput.wasReleased(Button::Up);
  const bool down = !up && mappedInput.wasReleased(Button::Down);
  if (up || down) {
    if (!cursor) {
      homeScreen(down ? 1 : -1);
      return;
    }
    if (count == 0) return;
    const int next = home::step(homeHits_, std::clamp(homeSelected_, 0, count - 1), down ? 1 : -1);
    if (next < 0 || next >= count) {
      homeScreen(next < 0 ? -1 : 1);
      return;
    }
    homeSelected_ = next;
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(Button::Confirm) && valid) {
    const home::Hit hit = homeHits_.hit[homeSelected_];
    homeActivate(hit.target, hit.index, mappedInput.getHeldTime() >= kHoldMs);
  }
}

// --- paint ------------------------------------------------------------------------

void BoBoReadActivity::drawHome() {
  static_assert(kRecentMax == home::kRecent);
  static_assert(home::kCoverSlots <= HomeCoverCache::MAX_COVERS);
  BoBoHomeUi::Page page;
  page.titleFont = boboread::titleFont();
  page.title = tr(STR_BOBOREAD_MAIN);
  page.screen = homeScreen_;
  page.carousel = homeCarousel_;
  page.tabTop = tabTop();
  page.user = this;
  page.paintCover = [](void* user, const boboread::flat::Box& box, const int slot) {
    auto& self = *static_cast<BoBoReadActivity*>(user);
    const reading::ShelfItem* book = nullptr;
    if (slot == home::kHeroSlot) book = self.source_.hero();
    else if (slot >= home::kYearSlot) book = slot - home::kYearSlot < static_cast<int>(self.yearBooks_.size())
                                                  ? &self.yearBooks_[slot - home::kYearSlot] : nullptr;
    else if (slot - home::kRecentSlot < static_cast<int>(self.source_.recent().size()))
      book = &self.source_.recent()[slot - home::kRecentSlot];
    return book && self.paintArt(box, slot, *book);
  };

  // The title row's ring and the gauge: real minutes only while they count.
  const bool counting = home_.signedIn && home_.clockValid;
  const uint32_t goalSeconds = goal::minutesOf(SETTINGS.readingGoalMinutes) * 60u;
  char todayMinutes[12], clock[16], goalLine[48];
  snprintf(todayMinutes, sizeof(todayMinutes), "%u", static_cast<unsigned>(home_.today / 60));
  goal::clock(home_.today, clock, sizeof(clock));
  snprintf(goalLine, sizeof(goalLine), tr(STR_BOBOREAD_GOAL_FMT), static_cast<int>(goalSeconds / 60));
  page.todayMinutes = counting ? todayMinutes : nullptr;
  page.todayPermille = counting ? goal::permille(home_.today, goalSeconds) : 0;
  page.goalHeading = tr(STR_BOBOREAD_GOAL);
  page.goalDesc = tr(STR_BOBOREAD_GOAL_DESC);
  page.goalState = !home_.signedIn     ? BoBoHomeUi::GoalState::SignedOut
                   : !home_.clockValid ? BoBoHomeUi::GoalState::NoClock
                                       : BoBoHomeUi::GoalState::Counting;
  page.goalToday = tr(STR_BOBOREAD_TODAY_PROGRESS);
  page.goalClock = clock;
  page.goalLine = goalLine;
  page.goalPermille = page.todayPermille;
  page.signedOut = tr(STR_RSTAT_SIGN_IN);
  page.signIn = tr(STR_RSTAT_SIGN_IN_BUTTON);
  page.noClock = tr(STR_RSTAT_CLOCK_HINT);

  page.emptyShelf = source_.bookCount() == 0;
  page.emptyTitle = tr(STR_BOBOREAD_HOME_NO_BOOKS);
  page.emptyHint = tr(STR_BOBOREAD_HOME_NO_BOOKS_HINT);
  page.emptyActions[page.emptyCount] = tr(STR_BOBOREAD_ADD_WIFI);
  page.emptyTargets[page.emptyCount++] = Target::EmptyWifi;
  if constexpr (boboread::kHasUsbDrive) {
    page.emptyActions[page.emptyCount] = tr(STR_BOBOREAD_ADD_USB);
    page.emptyTargets[page.emptyCount++] = Target::EmptyUsb;
  }
  page.emptyActions[page.emptyCount] = tr(STR_BOBOREAD_ADD_BROWSE);
  page.emptyTargets[page.emptyCount++] = Target::EmptyBrowse;

  // 继续阅读: "35% · 剩余约 3 小时".
  char heroStatus[96] = "";
  const reading::ShelfItem* hero = source_.hero();
  page.continueHeading = tr(STR_BOBOREAD_CONTINUE);
  page.noCurrent = tr(STR_BOBOREAD_HOME_EMPTY);
  page.openShelf = tr(STR_BOBOREAD_GO_LIBRARY);
  if (hero) {
    char left[48] = "";
    if (home_.left >= 60)
      snprintf(left, sizeof(left), tr(STR_BOBOREAD_LEFT_H_FMT), (home_.left + 30) / 60);
    else if (home_.left >= 0)
      snprintf(left, sizeof(left), tr(STR_BOBOREAD_LEFT_M_FMT), std::max(1, home_.left));
    snprintf(heroStatus, sizeof(heroStatus), *left ? "%d%% · %s" : "%d%%", percentOf(hero->progressPerMille), left);
    page.hero = {hero->title.empty() ? tr(STR_RSTAT_UNTITLED) : hero->title.c_str(), hero->author.c_str(), heroStatus};
    page.chapter = home_.chapter.empty() ? nullptr : home_.chapter.c_str();
  }
  page.pill1 = hero ? tr(STR_BOBOREAD_CONTINUE) : tr(STR_BOBOREAD_GO_LIBRARY);
  page.pill2 = hero ? page.hero.title : nullptr;

  // 之前读过: each card's status.
  const auto& recent = source_.recent();
  char recentStatus[home::kRecent][24];
  page.recentHeading = tr(STR_BOBOREAD_RECENT_BOOKS);
  page.recentCount = std::min<int>(static_cast<int>(recent.size()), home::kRecent);
  for (int i = 0; i < page.recentCount; ++i) {
    const auto& book = recent[i];
    const reading::ReadState state = source_.itemState(book);
    if (state == reading::ReadState::Finished)
      snprintf(recentStatus[i], sizeof(recentStatus[i]), "%s", tr(STR_BOBOREAD_FINISHED));
    else if (book.progressPerMille > 0)
      snprintf(recentStatus[i], sizeof(recentStatus[i]), "%d%%", percentOf(book.progressPerMille));
    else
      snprintf(recentStatus[i], sizeof(recentStatus[i]), "%s", tr(STR_BOBOREAD_UNREAD));
    page.recent[i] = {book.title.empty() ? tr(STR_RSTAT_UNTITLED) : book.title.c_str(), book.author.c_str(),
                      recentStatus[i]};
  }

  // The second screen: the week, the streak, this year, the week's total.
  static constexpr StrId kDays[7] = {StrId::STR_WEEKDAY_SHORT_1, StrId::STR_WEEKDAY_SHORT_2, StrId::STR_WEEKDAY_SHORT_3,
                                     StrId::STR_WEEKDAY_SHORT_4, StrId::STR_WEEKDAY_SHORT_5, StrId::STR_WEEKDAY_SHORT_6,
                                     StrId::STR_WEEKDAY_SHORT_7};
  page.showWeek = counting;
  for (int i = 0; i < 7; ++i) {
    page.weekLabels[i] = I18N.get(kDays[i]);
    page.week[i] = home_.week7[i];
  }
  char streak1[64], streak2[64], yearLine[64], weekLine[96];
  if (home_.streak > 0)
    snprintf(streak1, sizeof(streak1), tr(STR_BOBOREAD_STREAK_FMT), home_.streak);
  else
    snprintf(streak1, sizeof(streak1), "%s", tr(STR_BOBOREAD_STREAK_START));
  snprintf(streak2, sizeof(streak2), tr(STR_BOBOREAD_STREAK_BEST_FMT), home_.best);
  page.streak1 = streak1;
  page.streak2 = home_.best > 0 ? streak2 : nullptr;
  page.yearHeading = tr(STR_BOBOREAD_YEAR_BOOKS);
  page.yearCount = std::min<int>(static_cast<int>(yearBooks_.size()), home::kYearSlots);
  for (int i = 0; i < page.yearCount; ++i)
    page.year[i] = {yearBooks_[i].title.empty() ? tr(STR_RSTAT_UNTITLED) : yearBooks_[i].title.c_str(), nullptr,
                    nullptr};
  snprintf(yearLine, sizeof(yearLine), tr(STR_BOBOREAD_YEAR_FMT), static_cast<int>(home_.yearFinished),
           static_cast<int>(goal::yearOf(SETTINGS.yearlyBookGoal)));
  page.yearLine = yearLine;
  snprintf(weekLine, sizeof(weekLine), tr(STR_BOBOREAD_WEEK_TOTAL_FMT), readingstats::durationLong(home_.week).c_str(),
           readingstats::durationShort(home_.total).c_str());
  page.weekLine = weekLine;
  page.statsLine = tr(STR_BOBOREAD_OPEN_STATS);

  // The button cursor: the target it is on, or (a new screen) the first / last one once its targets are known.
  const bool cursor = !mappedInput.hasTouch();
  if (cursor && !homeFocusResolve_ && homeSelected_ >= 0 && homeSelected_ < homeHits_.count &&
      homeHits_.screen == homeScreen_) {
    page.focus = homeHits_.hit[homeSelected_].target;
    page.focusIndex = homeHits_.hit[homeSelected_].index;
  }
  home::Hits hits = BoBoHomeUi::draw(renderer, page);
  if (cursor && hits.count > 0 && (homeFocusResolve_ || page.focus == Target::None)) {
    int selected = homeFocusLast_ ? hits.count - 1 : std::clamp(homeSelected_, 0, hits.count - 1);
    if (homeFocusTarget_ != Target::None) {
      const int at = hits.find(homeFocusTarget_, homeCarousel_);
      if (at >= 0) selected = at;
    }
    page.focus = hits.hit[selected].target;
    page.focusIndex = hits.hit[selected].index;
    // Once more with the cursor drawn: still one refresh.
    renderer.clearScreen();
    drawStatus();
    hits = BoBoHomeUi::draw(renderer, page);
    homeSelected_ = selected;
  }
  homeFocusResolve_ = false;
  homeFocusLast_ = false;
  homeFocusTarget_ = Target::None;
  homeScreen_ = hits.screen;
  homeHits_ = hits;
}
