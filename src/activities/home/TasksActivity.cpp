#include "TasksActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "HapticFeedback.h"
#include "activities/home/LaterItemsActivity.h"
#include "activities/ai/SecretaryActivities.h"
#include "activities/planner/PlannerItemActivity.h"
#include "ai/CapsuleQueue.h"
#include "components/MainTabBarHelper.h"
#include "components/PlannerUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "planner/Agenda.h"
#include "util/TimeUtils.h"

namespace chrome = ui::chrome;
using planner::Date;

namespace {
// Header: the 现在 | 日 | 月 switch sits on the title line.
constexpr int kSegW = ui::pick(156, 195);
// The cloud's table is asked for again when ours is older than this (seconds).
constexpr uint32_t kTableMaxAge = 300;
constexpr int kSegH = ui::pick(32, 40);
constexpr int kSegTop = ui::pick(22, 27);  // under the status strip
constexpr int kTop = ui::pick(10, 12);     // header rule -> content
// Week strip: weekday initials, numerals (the selected day a black disc), load squares.
constexpr int kStripNumY = ui::pick(30, 38);
constexpr int kStripDiscD = ui::pick(34, 42);
constexpr int kStripLoadY = ui::pick(66, 82);
constexpr int kStripH = ui::pick(78, 96);
constexpr int kLoad = ui::pick(4, 5);
constexpr int kLoadGap = ui::pick(3, 4);
// Origin chips.
constexpr int kChipsTop = ui::pick(10, 12);
constexpr int kChipH = ui::pick(30, 38);
constexpr int kChipGap = ui::pick(8, 10);
constexpr int kChipGlyphRoom = ui::pick(18, 22);
constexpr int kChipsBottom = ui::pick(12, 14);
// List: section labels and the gap above a section.
constexpr int kLabelH = ui::pick(20, 25);
constexpr int kSectionGap = ui::pick(4, 6);
// Month grid.
constexpr int kMonthTitleH = ui::pick(44, 54);
constexpr int kKeyD = ui::pick(32, 40);
constexpr int kKeyGap = ui::pick(6, 8);
constexpr int kWeekdaysH = ui::pick(24, 30);
constexpr int kCellH = ui::pick(54, 68);
constexpr int kCellPad = ui::pick(6, 8);
constexpr int kDayDiscD = ui::pick(30, 38);
constexpr int kCellNumY = ui::pick(4, 5);
constexpr int kCellLoadY = ui::pick(38, 48);
constexpr int kCellLampD = ui::pick(7, 9);
constexpr int kPreviewRows = 2;
constexpr int kGap = ui::pick(6, 8);
constexpr int kBottomGap = ui::pick(4, 6);
constexpr int kRingGap = ui::pick(3, 4);

const char* weekdayShort(const int weekday) {
  static constexpr StrId kNames[] = {StrId::STR_WEEKDAY_SHORT_1, StrId::STR_WEEKDAY_SHORT_2, StrId::STR_WEEKDAY_SHORT_3,
                                     StrId::STR_WEEKDAY_SHORT_4, StrId::STR_WEEKDAY_SHORT_5, StrId::STR_WEEKDAY_SHORT_6,
                                     StrId::STR_WEEKDAY_SHORT_7};
  return I18N.get(kNames[std::clamp(weekday, 1, 7) - 1]);
}

// The planner day today, by the device's clock or else the table's day.
Date plannerToday() {
  Date today;
  planner::parseDate(planner::dayKey().c_str(), today);
  return today;
}

// Taps still queued for the cloud are newer than a day view that just arrived.
void settleDay(planner::DayView& day) {
  if (!planner::pendingOps()) return;
  std::vector<planner::Row> review, open;
  auto place = [&](planner::Row& row) {
    std::string planned;
    if (planner::overlay(row, &planned) && !planned.empty() && planned != day.day) return;  // moved to another day
    if (row.done())
      day.done.insert(day.done.begin(), std::move(row));
    else if (row.status == "dropped" || row.status == "someday")
      return;
    else if (row.needsReview)
      review.push_back(std::move(row));
    else
      open.push_back(std::move(row));
  };
  for (auto& row : day.review) place(row);
  for (auto& row : day.open) place(row);
  day.review = std::move(review);
  day.open = std::move(open);
}

Date firstOf(const Date& d) { return Date{d.year, d.month, 1}; }

// After a calendar view arrived (and the worker cached it): keep the SD cache
// bounded, planner::cachesToPrune picks what goes.
void pruneCalendarCaches(const std::string& path, const Date& today) {
  const std::string written = planner::calendarCacheName(path);
  if (written.empty()) return;
  std::string dir = planner::cachePath("x");
  dir.resize(dir.rfind('/'));
  std::vector<std::string> names;
  {
    auto folder = bobo::storage::open(dir.c_str());
    if (!folder || !folder.isDirectory()) return;
    for (auto entry = folder.openNextFile(); entry; entry = folder.openNextFile()) {
      char name[64];
      if (entry.isDirectory() || !entry.getName(name, sizeof(name))) continue;
      if (strncmp(name, "cal-", 4) == 0) names.emplace_back(name);
    }
  }
  for (const auto& name : planner::cachesToPrune(names, written + ".json", today))
    bobo::storage::remove((dir + "/" + name).c_str());
}

// A left-pointing chevron, the mirror of chrome::chevron, its left edge at leftX.
void chevronLeft(const GfxRenderer& renderer, const int leftX, const int centerY) {
  const int x = leftX + chrome::kChevronWidth;
  for (int i = 0; i <= chrome::kStroke; ++i) {
    renderer.drawLine(x - i, centerY - chrome::kChevronHalf, x - i - chrome::kChevronHalf, centerY, true);
    renderer.drawLine(x - i - chrome::kChevronHalf, centerY, x - i, centerY + chrome::kChevronHalf, true);
  }
}
}  // namespace

// ---- data ------------------------------------------------------------------

void TasksActivity::onEnter() {
  Activity::onEnter();
  for (auto& month : months_) month = makeUniqueNoThrow<planner::CalendarMonth>();
  today_ = plannerToday();
  todayKnown_ = today_.valid();
  if (todayKnown_) {
    selected_ = today_;
    shownMonth_ = firstOf(today_);
  }
  // 现在 draws the device's own table; the cloud's is asked for when ours is old.
  if (!planner::tableValid() || planner::tableAge() > kTableMaxAge) planner::requestSync();
  tableRevision_ = planner::tableRevision();
  tableSyncs_ = planner::tableSyncs();
  buildNow();
  voice::capsule::kick();
  requestUpdate();
}

void TasksActivity::loadCalendar() {
  if (calendarLoaded_) return;
  calendarLoaded_ = true;
  if (todayKnown_) {
    loadDay();
    loadMonths();
  } else {
    // No clock and no table yet: this month as the cloud counts it.
    monthFeeds_[0].load("calendar");
  }
  laterFeed_.load("items?view=later", "items-later");
  parseLater();
}

void TasksActivity::onExit() {
  dayFeed_.release(renderer);
  for (auto& feed : monthFeeds_) feed.release(renderer);
  laterFeed_.release(renderer);
  popup_.dismiss();
  Activity::onExit();
}

void TasksActivity::loadDay() {
  if (!selected_.valid()) return;
  const std::string key = planner::formatDate(selected_);
  dayFeed_.load("calendar?day=" + key, ("cal-day-" + key).c_str());
  parseDay();
}

void TasksActivity::parseDay() {
  // Rows move: the last draw's row targets no longer point anywhere.
  drawnRows_.clear();
  day_ = planner::DayView{};
  if (!dayFeed_.hasData()) return;
  planner::DayView view;
  if (planner::parseDayView(dayFeed_.data(), view) && view.day == planner::formatDate(selected_)) {
    settleDay(view);
    day_ = std::move(view);
  }
}

void TasksActivity::loadMonth(const int slot, const int year, const int month, const bool force) {
  const std::string key = planner::formatMonth(year, month);
  const std::string path = "calendar?month=" + key;
  if (!force && monthFeeds_[slot].path() == path) return;
  monthFeeds_[slot].load(path, ("cal-month-" + key).c_str());
  parseMonth(slot);
}

void TasksActivity::loadMonths(const bool force) {
  if (!selected_.valid()) return;
  if (layer_ == Layer::Month) {
    loadMonth(0, shownMonth_.year, shownMonth_.month, force);
    return;
  }
  // The week may straddle two months.
  const Date monday = planner::weekStart(selected_);
  const Date sunday = planner::addDays(monday, 6);
  loadMonth(0, monday.year, monday.month, force);
  if (sunday.month != monday.month) loadMonth(1, sunday.year, sunday.month, force);
}

void TasksActivity::parseMonth(const int slot) {
  if (!months_[slot]) return;
  planner::CalendarMonth& month = *months_[slot];
  month.valid = false;
  if (monthFeeds_[slot].hasData()) planner::parseCalendarMonth(monthFeeds_[slot].data(), month);
  if (!selected_.valid() && slot == 0 && month.valid) {
    // Learned the month from the cloud; its first day stands in for today.
    selected_ = Date{month.year, month.month, 1};
    shownMonth_ = selected_;
    loadDay();
  }
}

void TasksActivity::parseLater() {
  laterCount_ = 0;
  if (!laterFeed_.hasData()) return;
  for (JsonVariantConst section : laterFeed_.data()["sections"].as<JsonArrayConst>())
    laterCount_ += static_cast<int>(section["rows"].as<JsonArrayConst>().size());
}

const planner::CalendarDay* TasksActivity::calendarDay(const Date& date) const {
  for (const auto& month : months_)
    if (month && month->holds(date)) return month->day(date.day);
  return nullptr;
}

void TasksActivity::reloadAll() {
  loadDay();
  loadMonths(true);
  laterFeed_.load("items?view=later", "items-later");
  requestUpdate();
}

void TasksActivity::selectDay(const Date& day) {
  if (!day.valid()) return;
  selected_ = day;
  scroll_ = 0;
  if (layer_ == Layer::Month && (day.year != shownMonth_.year || day.month != shownMonth_.month))
    shownMonth_ = firstOf(day);
  loadDay();
  loadMonths();
  requestUpdate();
}

void TasksActivity::stepWeek(const int direction) { selectDay(planner::addDays(selected_, 7 * direction)); }

void TasksActivity::stepMonth(const int direction) {
  shownMonth_ = planner::addMonths(shownMonth_, direction);
  // Today when it is in that month, else its first day.
  const bool here = todayKnown_ && today_.year == shownMonth_.year && today_.month == shownMonth_.month;
  selectDay(here ? today_ : shownMonth_);
}

void TasksActivity::page(const int direction) {
  if (direction > 0 && moreBelow_)
    scroll_ += std::max(1, pageItems_ - 1);
  else if (direction < 0 && scroll_ > 0)
    scroll_ = std::max(0, scroll_ - std::max(1, pageItems_ - 1));
  else
    return;
  requestUpdate();
}

// ---- actions ---------------------------------------------------------------

void TasksActivity::act(const planner::Row& row, const char* op) {
  if (row.id.empty() || row.job) return;
  const std::string id = row.id;
  planner::act(id, op);
  // The day's lists show it at once; the cloud hears of it with the next sync.
  const std::string what = op;
  auto take = [&](std::vector<planner::Row>& list, planner::Row& out) {
    for (auto it = list.begin(); it != list.end(); ++it) {
      if (it->id != id) continue;
      out = std::move(*it);
      list.erase(it);
      return true;
    }
    return false;
  };
  planner::Row moved;
  const bool found = take(day_.review, moved) || take(day_.open, moved);
  if (found && what == "done") {
    moved.status = "done";
    moved.needsReview = false;
    day_.done.insert(day_.done.begin(), std::move(moved));
  } else if (found && what == "accept") {
    moved.needsReview = false;
    if (moved.origin == planner::Origin::Ai) moved.origin = planner::Origin::Mixed;
    day_.open.push_back(std::move(moved));
    planner::sortAgenda(day_.open);
  }
  drawnRows_.clear();
}

void TasksActivity::openRow(const planner::Row& row) {
  if (row.job) {
    // BoBo's brief: its words, when delivered.
    if (row.text.empty()) return;
    const char* options[] = {tr(STR_TASKS_ACCEPT)};
    popup_.showMessage(row.title.c_str(), row.text.c_str(), options, 1, 0, nullptr);
    requestUpdate();
    return;
  }
  if (row.id.empty()) return;
  if (!row.turn.empty()) {
    // A2-2: an item in a conversation with BoBo opens its conversation (cached thread, local reply).
    auto thread = makeUniqueNoThrow<SecretaryThreadActivity>(renderer, mappedInput, row.id, row.title);
    if (!thread) return;
    startActivityForResult(std::move(thread), [this](const ActivityResult&) {
      RenderLock stateLock;
      parseDay();
      requestUpdate();
    });
    return;
  }
  auto page = makeUniqueNoThrow<PlannerItemActivity>(renderer, mappedInput, row.id);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    RenderLock stateLock;  // result handlers run unlocked; render() reads the day and the rows
    // What the item page changed is queued in the table: show it in the day's lists too.
    parseDay();
    requestUpdate();
  });
}

void TasksActivity::activate(const Target& target) {
  const planner::Row* row =
      target.index >= 0 && target.index < static_cast<int>(drawnRows_.size()) ? drawnRows_[target.index] : nullptr;
  switch (target.kind) {
    case Kind::Layer:
      layer_ = static_cast<Layer>(std::clamp(target.index, 0, 2));
      if (layer_ == Layer::Month && selected_.valid()) shownMonth_ = firstOf(selected_);
      cursor_ = 0;
      if (layer_ != Layer::Now) {
        loadCalendar();
        loadMonths();
      }
      break;
    case Kind::Day:
      if (layer_ == Layer::Day)
        selectDay(planner::addDays(planner::weekStart(selected_), target.index));
      else
        selectDay(Date{shownMonth_.year, shownMonth_.month, target.index});
      return;
    case Kind::Filter:
      filter_ = static_cast<planner::OriginFilter>(target.index);
      scroll_ = 0;
      break;
    case Kind::RowOpen:
      if (row) openRow(*row);
      break;
    case Kind::RowCheck:
      if (row) act(*row, "done");
      break;
    case Kind::RowAccept:
      if (row) act(*row, "accept");
      break;
    case Kind::RowDismiss:
      if (row) act(*row, "dismiss");
      break;
    case Kind::ToggleDone:
      showDone_ = !showDone_;
      break;
    case Kind::Later: {
      auto page = makeUniqueNoThrow<LaterItemsActivity>(renderer, mappedInput);
      if (page)
        startActivityForResult(std::move(page), [this](const ActivityResult&) {
          RenderLock stateLock;  // result handlers run unlocked; render() reads the day and the rows
          reloadAll();
          requestUpdate();
        });
      return;
    }
    case Kind::MonthStep:
      stepMonth(target.index);
      return;
    case Kind::OpenDay:
      layer_ = Layer::Day;
      scroll_ = 0;
      cursor_ = 0;
      loadMonths();
      break;
    case Kind::Retry:
      reloadAll();
      return;
    case Kind::Page:
      page(target.index);
      return;
    case Kind::NowDone:
    case Kind::NowFocus:
    case Kind::NowSwap:
    case Kind::NowUndo:
    case Kind::NowCheck:
    case Kind::NowOpen:
    case Kind::NowAsk:
      actNow(target);
      break;
    case Kind::None:
      return;
  }
  requestUpdate();
}

void TasksActivity::handleTap(const int x, const int y) {
  // Later targets sit on top (a row's glyph and pills inside the row).
  for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
    const Rect& r = it->rect;
    if (x < r.x || x >= r.x + r.width || y < r.y || y >= r.y + r.height) continue;
    haptic_feedback::touchAction();
    notice_.clear();
    const Target target = *it;
    activate(target);
    return;
  }
}

void TasksActivity::loop() {
  RenderLock stateLock;  // render() reads the views, the targets and the rows
  const Date anchor = todayKnown_ ? today_ : Date{};
  if (dayFeed_.poll()) {
    if (dayFeed_.state() == PlannerFeed::State::Ready) pruneCalendarCaches(dayFeed_.path(), anchor);
    parseDay();
    requestUpdate();
  }
  for (int slot = 0; slot < 2; ++slot) {
    if (monthFeeds_[slot].poll()) {
      if (monthFeeds_[slot].state() == PlannerFeed::State::Ready) pruneCalendarCaches(monthFeeds_[slot].path(), anchor);
      parseMonth(slot);
      requestUpdate();
    }
  }
  if (laterFeed_.poll()) {
    parseLater();
    requestUpdate();
  }
  if (tableRevision_ != planner::tableRevision()) {
    tableRevision_ = planner::tableRevision();
    buildNow();
    // Routine changes stay quiet; a refusal from the cloud is the notice.
    const std::string refused = planner::takeNotice();
    if (!refused.empty()) notice_ = refused;
    requestUpdate();
  }
  if (tableSyncs_ != planner::tableSyncs()) {
    // The cloud's table came back: the day shown in the calendar layers is older than it now.
    tableSyncs_ = planner::tableSyncs();
    if (calendarLoaded_ && layer_ != Layer::Now) loadDay();
  }
  if (popup_.isActive()) {
    popup_.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }

  // A week or a month back and forth; 现在 has nothing to step through.
  auto step = [this](const int direction) {
    if (layer_ == Layer::Day)
      stepWeek(direction);
    else if (layer_ == Layer::Month)
      stepMonth(direction);
  };
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (MainTabBarHelper::handleTouch(x, y, renderer, MainTab::Tasks)) return;
    handleTap(x, y);
    return;
  }
  switch (mappedInput.wasSwipe()) {
    case MappedInputManager::SwipeDir::Left:
      step(1);
      return;
    case MappedInputManager::SwipeDir::Right:
      if (mappedInput.wasBackGesture()) break;
      step(-1);
      return;
    case MappedInputManager::SwipeDir::Up:
      if (layer_ == Layer::Day) page(1);
      return;
    case MappedInputManager::SwipeDir::Down:
      if (layer_ == Layer::Day) page(-1);
      return;
    default:
      break;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    activityManager.goHome();
    return;
  }
  if constexpr (buttonui::kEnabled) {
    // Button boards: the front 上一个 / 下一个 walk the rows (the navigator below);
    // the side keys page the day and step the month, a long press steps the week.
    if (mappedInput.wasLongPressed(MappedInputManager::Button::PageForward, 600)) {
      step(1);
      return;
    }
    if (mappedInput.wasLongPressed(MappedInputManager::Button::PageBack, 600)) {
      step(-1);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::PageForward)) {
      if (layer_ == Layer::Day) page(1); else step(1);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::PageBack)) {
      if (layer_ == Layer::Day) page(-1); else step(-1);
      return;
    }
  } else {
    if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      step(-1);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      step(1);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::PageForward)) {
      page(1);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::PageBack)) {
      page(-1);
      return;
    }
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (cursor_ >= 0 && cursor_ < static_cast<int>(stops_.size())) {
      const Target target = targets_[stops_[cursor_]];
      activate(target);
    }
    return;
  }
  const int count = static_cast<int>(stops_.size());
  navigator_.onNext([this, count] {
    if (count == 0) return;
    cursor_ = (cursor_ + 1) % count;
    requestUpdate();
  });
  navigator_.onPrevious([this, count] {
    if (count == 0) return;
    cursor_ = (cursor_ + count - 1) % count;
    requestUpdate();
  });
}

// ---- drawing ---------------------------------------------------------------

void TasksActivity::addTarget(const Rect& rect, const Kind kind, const int index, const bool stop) {
  Target t;
  t.rect = rect;
  t.kind = kind;
  t.index = index;
  targets_.push_back(t);
  if (stop) stops_.push_back(static_cast<int>(targets_.size()) - 1);
}

std::string TasksActivity::dayLabel(const Date& date) const {
  char label[64];
  if (todayKnown_ && date == today_)
    snprintf(label, sizeof(label), tr(STR_TASKS_TODAY_LABEL_FMT), date.month, date.day);
  else
    snprintf(label, sizeof(label), tr(STR_TASKS_DATE_FMT), date.month, date.day, weekdayShort(planner::weekday(date)));
  return label;
}

void TasksActivity::drawSegments() {
  const auto& m = UITheme::getInstance().getMetrics();
  const int right = renderer.getScreenWidth() - m.contentSidePadding;
  const Rect rect{right - kSegW, m.topPadding + m.batteryBarHeight + kSegTop, kSegW, kSegH};
  const char* labels[] = {tr(STR_TASKS_LAYER_NOW), tr(STR_TASKS_LAYER_DAY), tr(STR_TASKS_LAYER_MONTH)};
  chrome::segmented(renderer, rect, labels, 3, static_cast<int>(layer_), UI_10_FONT_ID);
  for (int i = 0; i < 3; ++i) {
    const Rect seg = chrome::segmentRect(rect, 3, i);
    const int grow = std::max(0, (chrome::kTouch - seg.height) / 2);
    addTarget(Rect{seg.x, seg.y - grow, seg.width, seg.height + grow * 2}, Kind::Layer, i);
  }
}

void TasksActivity::drawLoad(const int cx, const int y, const planner::CalendarDay* day) const {
  if (!day) return;
  const planner::Load load = planner::loadOf(*day);
  const int n = load.filled + load.hollow;
  if (n <= 0) return;
  const int width = n * kLoad + (n - 1) * kLoadGap;
  for (int k = 0; k < n; ++k) {
    const int x = cx - width / 2 + k * (kLoad + kLoadGap);
    if (k < load.filled)
      renderer.fillRect(x, y, kLoad, kLoad, true);
    else
      renderer.drawRect(x, y, kLoad, kLoad, true);
  }
}

int TasksActivity::drawWeekStrip(const int top) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int width = renderer.getScreenWidth() - side * 2;
  const int bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  const Date monday = planner::weekStart(selected_);
  for (int i = 0; i < 7; ++i) {
    const Date d = planner::addDays(monday, i);
    const int x0 = side + width * i / 7;
    const int x1 = side + width * (i + 1) / 7;
    const int cx = (x0 + x1) / 2;
    const char* initial = weekdayShort(i + 1);
    renderer.drawText(SMALL_FONT_ID, cx - renderer.getTextWidth(SMALL_FONT_ID, initial) / 2, top, initial);
    char num[12];
    snprintf(num, sizeof(num), "%d", d.day);
    const int numY = top + kStripNumY;
    const int discY = numY + bodyH / 2 - kStripDiscD / 2;
    const bool selected = d == selected_;
    if (selected)
      chrome::fillCircle(renderer, cx - kStripDiscD / 2, discY, kStripDiscD);
    else if (todayKnown_ && d == today_)
      chrome::strokeCircle(renderer, cx - kStripDiscD / 2, discY, kStripDiscD);
    renderer.drawText(UI_10_FONT_ID, cx - renderer.getTextWidth(UI_10_FONT_ID, num) / 2, numY, num, !selected);
    drawLoad(cx, top + kStripLoadY, calendarDay(d));
    addTarget(Rect{x0, top, x1 - x0, kStripH}, Kind::Day, i);
  }
  return top + kStripH;
}

int TasksActivity::drawChips(const int top) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int right = renderer.getScreenWidth() - side;
  static constexpr StrId kLabels[] = {StrId::STR_TASKS_ALL_FMT, StrId::STR_TASKS_MINE_FMT, StrId::STR_TASKS_BOBO_FMT,
                                      StrId::STR_TASKS_TOGETHER_FMT};
  static constexpr planner::Glyph kGlyphs[] = {planner::Glyph::Human, planner::Glyph::Human, planner::Glyph::Ai,
                                               planner::Glyph::Mixed};
  int x = side;
  for (int i = 0; i < 4; ++i) {
    const auto filter = static_cast<planner::OriginFilter>(i);
    char label[32];
    snprintf(label, sizeof(label), I18N.get(kLabels[i]), day_.valid ? planner::countFor(day_, filter) : 0);
    const int leading = i == 0 ? 0 : kChipGlyphRoom;
    const int w = chrome::chipWidth(renderer, SMALL_FONT_ID, label, leading);
    if (x + w > right) break;
    const bool selected = filter_ == filter;
    const Rect chip{x, top, w, kChipH};
    chrome::chip(renderer, chip, SMALL_FONT_ID, label, selected, leading);
    if (leading)
      plannerui::glyph(renderer, kGlyphs[i], planner::GlyphState::Todo,
                       x + chrome::kChipPad + plannerui::kInlineGlyphD / 2, top + kChipH / 2, plannerui::kInlineGlyphD,
                       !selected);
    const int grow = std::max(0, (chrome::kTouch - kChipH) / 2);
    addTarget(Rect{x, top - grow, w + kChipGap, kChipH + grow * 2}, Kind::Filter, i);
    x += w + kChipGap;
  }
  return top + kChipH;
}

void TasksActivity::buildItems(std::vector<Item>& items) const {
  auto message = [&](std::string text, std::string hint = {}) {
    Item item;
    item.type = Item::Type::Message;
    item.text = std::move(text);
    item.hint = std::move(hint);
    items.push_back(std::move(item));
  };
  if (!day_.valid) {
    if (dayFeed_.state() == PlannerFeed::State::Failed)
      message(dayFeed_.error(), tr(STR_TASKS_RETRY_HINT));
    else
      message(tr(STR_LOADING));
    return;
  }
  auto label = [&](std::string text) {
    Item item;
    item.type = Item::Type::Label;
    item.text = std::move(text);
    items.push_back(std::move(item));
  };
  auto rows = [&](const std::vector<planner::Row>& list, const bool review) {
    for (const auto& row : list) {
      if (!planner::passes(row, filter_)) continue;
      Item item;
      item.type = Item::Type::Row;
      item.row = &row;
      item.review = review;
      items.push_back(std::move(item));
    }
  };
  auto count = [&](const std::vector<planner::Row>& list) {
    return static_cast<int>(
        std::count_if(list.begin(), list.end(), [&](const planner::Row& r) { return planner::passes(r, filter_); }));
  };
  char text[64];
  if (const int n = count(day_.review)) {
    snprintf(text, sizeof(text), tr(STR_TASKS_REVIEW_FMT), n);
    label(text);
    rows(day_.review, true);
  }
  label(dayLabel(selected_));
  const int open = count(day_.open);
  rows(day_.open, false);
  const int done = count(day_.done);
  if (!open && done == 0 && items.size() == 1) message(tr(STR_TASKS_EMPTY_DAY), tr(STR_TASKS_EMPTY_HINT));
  if (done) {
    Item toggle;
    toggle.type = Item::Type::DoneToggle;
    snprintf(text, sizeof(text), tr(STR_TASKS_DONE_FMT), done);
    toggle.text = text;
    items.push_back(std::move(toggle));
    if (showDone_) rows(day_.done, false);
  }
  // Last: what has no day at all (以后), when there is any.
  if (laterCount_ > 0) {
    Item later;
    later.type = Item::Type::Later;
    snprintf(text, sizeof(text), tr(STR_TASKS_LATER_FMT), laterCount_);
    later.text = text;
    items.push_back(std::move(later));
  }
}

int TasksActivity::itemHeight(const Item& item) const {
  switch (item.type) {
    case Item::Type::Row:
      return plannerui::agendaRowHeight(renderer);
    case Item::Type::Message:
      return renderer.getLineHeight(UI_10_FONT_ID) +
             (item.hint.empty() ? 0 : renderer.getLineHeight(SMALL_FONT_ID) + kGap / 2) + kGap;
    case Item::Type::Later:
      return std::max(kLabelH + kSectionGap * 2, chrome::kTouch * 3 / 4);
    default:
      return kLabelH + kSectionGap;
  }
}

void TasksActivity::drawRow(const planner::Row& row, const int y, const bool review) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int width = renderer.getScreenWidth() - side * 2;
  std::string meta = plannerui::metaOf(row);
  if (row.status == "doing") {
    // In progress: how long, when the cloud says when it started.
    const uint32_t now = TimeUtils::getCurrentValidTimestamp();
    char doing[64];
    if (row.startedAt && now >= row.startedAt)
      snprintf(doing, sizeof(doing), tr(STR_TASKS_FOCUSING_FMT), static_cast<int>((now - row.startedAt) / 60));
    else
      snprintf(doing, sizeof(doing), "%s", tr(STR_TODAY_FOCUSING));
    meta = doing;
  }
  auto line = plannerui::lineOf(row, meta);
  // BoBo asked about it: the mark says so; row and mark both open the conversation (openRow).
  const bool awaiting = !review && planner::awaitsAnswer(row);
  if (review) {
    line.pills[0] = tr(STR_TASKS_ACCEPT);
    line.pills[1] = tr(STR_TASKS_DISMISS);
  } else if (awaiting) {
    line.pills[0] = tr(STR_TASK_AWAITING);
  }
  const auto hit = plannerui::agendaRow(renderer, line, side, y, width);
  const int index = static_cast<int>(drawnRows_.size());
  drawnRows_.push_back(&row);
  addTarget(hit.row, Kind::RowOpen, index);
  if (review) {
    // Only the pills answer a proposal; the rest of the row opens it.
    addTarget(hit.pills[0], Kind::RowAccept, index, false);
    addTarget(hit.pills[1], Kind::RowDismiss, index, false);
  } else if (awaiting) {
    addTarget(hit.pills[0], Kind::RowOpen, index, false);
    if (!row.event) addTarget(hit.glyph, Kind::RowCheck, index, false);
  } else if (!row.event && !row.job && !row.done()) {
    addTarget(hit.glyph, Kind::RowCheck, index, false);
  }
}

void TasksActivity::drawItem(const Item& item, const int y) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int right = renderer.getScreenWidth() - side;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  switch (item.type) {
    case Item::Type::Row:
      drawRow(*item.row, y, item.review);
      break;
    case Item::Type::Label:
      chrome::sectionLabel(renderer, side, y + kSectionGap, item.text.c_str());
      break;
    case Item::Type::DoneToggle: {
      const int ly = y + kSectionGap;
      chrome::sectionLabel(renderer, side, ly, item.text.c_str());
      const int cx = side + chrome::sectionLabelWidth(renderer, item.text.c_str()) + ui::pick(14, 18);
      if (showDone_) {
        // Open: the caret points up.
        const int half = ui::pick(5, 6);
        const int cy = ly + smallH / 2 + 1;
        renderer.drawLine(cx - half, cy + half / 2, cx, cy - half / 2, chrome::kStroke, true);
        renderer.drawLine(cx, cy - half / 2, cx + half, cy + half / 2, chrome::kStroke, true);
      } else {
        plannerui::caret(renderer, cx, ly + smallH / 2 + 1);
      }
      addTarget(Rect{side, y, right - side, std::max(kLabelH + kSectionGap, chrome::kTouch * 3 / 4)}, Kind::ToggleDone);
      break;
    }
    case Item::Type::Later: {
      // 以后 · N 件 ›, opening the undated items.
      const int h = itemHeight(item);
      chrome::sectionLabel(renderer, side, y + (h - smallH) / 2, item.text.c_str());
      chrome::chevron(renderer, right, y + h / 2);
      addTarget(Rect{side, y, right - side, h}, Kind::Later);
      break;
    }
    case Item::Type::Message: {
      plannerui::line(renderer, UI_10_FONT_ID, side, y, right - side, item.text);
      if (!item.hint.empty())
        plannerui::line(renderer, SMALL_FONT_ID, side, y + renderer.getLineHeight(UI_10_FONT_ID) + kGap / 2,
                        right - side, item.hint);
      if (!day_.valid && dayFeed_.state() == PlannerFeed::State::Failed)
        addTarget(Rect{side, y, right - side, itemHeight(item)}, Kind::Retry);
      break;
    }
  }
}

void TasksActivity::drawDayLayer(const int top, int bottom) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int right = renderer.getScreenWidth() - side;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  int y = drawWeekStrip(top);
  chrome::rule(renderer, side, y, right - side);
  y = drawChips(y + kChipsTop) + kChipsBottom;
  if (!notice_.empty()) {
    plannerui::line(renderer, SMALL_FONT_ID, side, y, right - side, notice_);
    y += smallH + kGap;
  }

  std::vector<Item> items;
  buildItems(items);
  scroll_ = std::clamp(scroll_, 0, std::max(0, static_cast<int>(items.size()) - 1));
  int total = 0;
  for (size_t i = scroll_; i < items.size(); ++i) total += itemHeight(items[i]);
  // Paging: when the rest does not fit, the bottom line holds the page keys.
  const bool paged = scroll_ > 0 || y + total > bottom;
  const int listBottom = paged ? bottom - kLabelH - kGap : bottom;
  pageItems_ = 0;
  moreBelow_ = false;
  for (size_t i = scroll_; i < items.size(); ++i) {
    const int h = itemHeight(items[i]);
    if (y + h > listBottom) {
      moreBelow_ = true;
      break;
    }
    drawItem(items[i], y);
    y += h;
    ++pageItems_;
  }
  if (!paged) return;
  // Page keys: ‹ up on the left half, › down on the right half of the bottom line.
  const int py = bottom - kLabelH;
  const int cy = py + kLabelH / 2;
  const int mid = (side + right) / 2;
  if (scroll_ > 0) {
    const int half = ui::pick(5, 6);
    renderer.drawLine(mid - kGap * 3 - half, cy + half / 2, mid - kGap * 3, cy - half / 2, chrome::kStroke, true);
    renderer.drawLine(mid - kGap * 3, cy - half / 2, mid - kGap * 3 + half, cy + half / 2, chrome::kStroke, true);
    addTarget(Rect{side, py - kGap, mid - side, kLabelH + kGap * 2}, Kind::Page, -1);
  }
  if (moreBelow_) {
    plannerui::caret(renderer, mid + kGap * 3, cy);
    addTarget(Rect{mid, py - kGap, right - mid, kLabelH + kGap * 2}, Kind::Page, 1);
  }
}

void TasksActivity::drawMonthLayer(const int top, const int bottom) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  const int right = renderer.getScreenWidth() - side;
  const int width = right - side;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int bodyH = renderer.getLineHeight(UI_10_FONT_ID);
  int y = top;

  // 2026年10月 and the round ‹ › keys.
  char title[32];
  snprintf(title, sizeof(title), tr(STR_TASKS_MONTH_FMT), shownMonth_.year, shownMonth_.month);
  renderer.drawText(UI_12_FONT_ID, side, y, title);
  const int keyY = y + (renderer.getLineHeight(UI_12_FONT_ID) - kKeyD) / 2;
  const int nextX = right - kKeyD;
  const int prevX = nextX - kKeyGap - kKeyD;
  chrome::strokeCircle(renderer, prevX, keyY, kKeyD);
  chrome::strokeCircle(renderer, nextX, keyY, kKeyD);
  chevronLeft(renderer, prevX + (kKeyD - chrome::kChevronWidth) / 2 - 1, keyY + kKeyD / 2);
  chrome::chevron(renderer, nextX + (kKeyD + chrome::kChevronWidth) / 2 + 1, keyY + kKeyD / 2);
  const int grow = std::max(0, (chrome::kTouch - kKeyD) / 2);
  addTarget(Rect{prevX - grow, keyY - grow, kKeyD + grow * 2, kKeyD + grow * 2}, Kind::MonthStep, -1);
  addTarget(Rect{nextX - grow / 2, keyY - grow, kKeyD + grow, kKeyD + grow * 2}, Kind::MonthStep, 1);
  y += kMonthTitleH;

  for (int i = 0; i < 7; ++i) {
    const char* initial = weekdayShort(i + 1);
    const int cx = side + width * (2 * i + 1) / 14;
    renderer.drawText(SMALL_FONT_ID, cx - renderer.getTextWidth(SMALL_FONT_ID, initial) / 2, y, initial);
  }
  y += kWeekdaysH;
  chrome::rule(renderer, side, y, width);

  // Monday-first grid of 5-6 weeks; other months' days are small and unmarked.
  const planner::CalendarMonth* month = months_[0] && months_[0]->holds(shownMonth_) ? months_[0].get() : nullptr;
  const int startWeekday = month ? month->startWeekday : planner::weekday(shownMonth_);
  const int days = planner::daysInMonth(shownMonth_.year, shownMonth_.month);
  const int lead = startWeekday - 1;
  const int weeks = (lead + days + 6) / 7;
  const Date start = planner::addDays(shownMonth_, -lead);
  for (int k = 0; k < weeks * 7; ++k) {
    const Date d = planner::addDays(start, k);
    const int c = k % 7;
    const int cellTop = y + kCellPad + (k / 7) * kCellH;
    const int x0 = side + width * c / 7;
    const int x1 = side + width * (c + 1) / 7;
    const int cx = (x0 + x1) / 2;
    char num[12];
    snprintf(num, sizeof(num), "%d", d.day);
    if (d.month != shownMonth_.month) {
      renderer.drawText(SMALL_FONT_ID, cx - renderer.getTextWidth(SMALL_FONT_ID, num) / 2, cellTop + kCellNumY + 2,
                        num);
      continue;
    }
    const bool isToday = todayKnown_ && d == today_;
    const bool isSelected = d == selected_;
    const int numY = cellTop + kCellNumY;
    const int discY = numY + bodyH / 2 - kDayDiscD / 2;
    if (isToday)
      chrome::fillCircle(renderer, cx - kDayDiscD / 2, discY, kDayDiscD);
    else if (isSelected)
      chrome::strokeCircle(renderer, cx - kDayDiscD / 2, discY, kDayDiscD);
    renderer.drawText(UI_10_FONT_ID, cx - renderer.getTextWidth(UI_10_FONT_ID, num) / 2, numY, num, !isToday);
    const planner::CalendarDay* day = month ? month->day(d.day) : nullptr;
    drawLoad(cx, cellTop + kCellLoadY, day);
    // The lamp: something important still open (from today on).
    if (day && day->important > 0 && (!todayKnown_ || planner::compare(d, today_) >= 0)) {
      const int lampX = cx + kDayDiscD / 2 - kCellLampD / 2;
      // On today's disc a white halo keeps the lamp apart from it.
      if (isToday) chrome::fillCircle(renderer, lampX - 2, discY - 2, kCellLampD + 4, false);
      chrome::fillCircle(renderer, lampX, discY, kCellLampD);
    }
    addTarget(Rect{x0, cellTop - kCellPad / 2, x1 - x0, kCellH}, Kind::Day, d.day);
  }
  y += kCellPad + weeks * kCellH;
  chrome::rule(renderer, side, y, width);
  y += kGap + 2;

  // The selected day: its label, the first rows, and the way into 日.
  if (!selected_.valid()) return;
  std::string label = dayLabel(selected_);
  const planner::CalendarDay* day = calendarDay(selected_);
  const int count = day_.valid ? day_.count() : day ? day->open() + day->done : -1;
  if (count >= 0) {
    char suffix[32];
    snprintf(suffix, sizeof(suffix), tr(STR_TASKS_COUNT_FMT), count);
    label += suffix;
  }
  chrome::sectionLabel(renderer, side, y, label.c_str());
  y += kLabelH;
  const int rowH = plannerui::agendaRowHeight(renderer);
  const int linkH = smallH + kGap * 2;
  int shown = 0;
  if (day_.valid) {
    for (const auto* list : {&day_.review, &day_.open, &day_.done}) {
      for (const auto& row : *list) {
        if (shown == kPreviewRows || y + rowH > bottom - linkH) break;
        drawRow(row, y, false);
        y += rowH;
        ++shown;
      }
    }
  }
  if (y + linkH > bottom) return;
  const char* open = tr(STR_TASKS_OPEN_DAY);
  const int ow = renderer.getTextWidth(SMALL_FONT_ID, open);
  const int textRight = right - chrome::kChevronWidth - kGap;
  renderer.drawText(SMALL_FONT_ID, textRight - ow, y + kGap / 2, open);
  chrome::chevron(renderer, right, y + kGap / 2 + smallH / 2);
  addTarget(Rect{textRight - ow - kGap * 2, y - kGap / 2, right - textRight + ow + kGap * 2, linkH}, Kind::OpenDay);
}

void TasksActivity::render(RenderLock&&) {
  renderer.clearScreen();
  targets_.clear();
  stops_.clear();
  drawnRows_.clear();
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_TAB_TASKS), nullptr, false);
  drawSegments();
  const int top = m.topPadding + m.headerHeight + kTop;
  const int bottom = h - MainTabBarHelper::TAB_BAR_HEIGHT - MainTabBarHelper::ORB_CONTENT_RISE - kBottomGap;
  if (layer_ == Layer::Now)
    drawNowLayer(top, bottom);
  else if (layer_ == Layer::Day)
    drawDayLayer(top, bottom);
  else
    drawMonthLayer(top, bottom);
  if (!mappedInput.hasTouch() && !stops_.empty()) {
    cursor_ = std::clamp(cursor_, 0, static_cast<int>(stops_.size()) - 1);
    const Rect& r = targets_[stops_[cursor_]].rect;
    renderer.drawRoundedRect(r.x - kRingGap, r.y - kRingGap, r.width + kRingGap * 2, r.height + kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);
  }
  MainTabBarHelper::drawBottomBar(renderer, MainTab::Tasks);
  if constexpr (buttonui::kEnabled) {
    const auto labels = mappedInput.mapLabels(tr(STR_BH_BACK), tr(STR_CONFIRM), tr(STR_BH_PREV), tr(STR_BH_NEXT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  if (popup_.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
