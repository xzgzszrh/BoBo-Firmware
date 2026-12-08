#pragma once

#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "activities/planner/PlannerFeed.h"
#include "components/OptionPopup.h"
#include "components/themes/BaseTheme.h"
#include "planner/Calendar.h"
#include "planner/PlannerTable.h"
#include "util/ButtonNavigator.h"

// The system's 事项 tab (Braun v2) in two layers
// under a 日 | 月 switch. 日: a week strip (load squares per day), the origin
// chips that are both legend and filter (全部 / ○我 / □BoBo / ◇一起), then the
// selected day: BoBo's proposals waiting for a yes (好 / 不用), the open items
// and BoBo's jobs in time order, 已完成 folded away, and the undated items
// (以后) behind a last row. 月: the month grid
// with today's disc, the selected day's ring, load squares and lamps, and a
// preview of the selected day. Both read GET planner/calendar (?day=, ?month=)
// and show their SD cache first, so they also work offline.
class TasksActivity final : public Activity {
 public:
  TasksActivity(GfxRenderer& renderer, MappedInputManager& mappedInput) : Activity("Tasks", renderer, mappedInput) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  MainTab mainTab() const override { return MainTab::Tasks; }
  // As Home and 我的: input during a frame waits in ActivityManager's queue and
  // loop() runs once the frame is out. Otherwise loop()'s render lock held the
  // main loop for the whole draw and refresh (~600 ms) on every redraw.
  bool buffersInputDuringRender() const override { return true; }

 private:
  enum class Layer : uint8_t { Now, Day, Month };
  enum class Kind : uint8_t {
    None,
    Layer,       // index: Layer
    Day,         // index: days from the week's Monday (日) or the day of the month (月)
    Filter,      // index: planner::OriginFilter
    RowOpen,     // index: drawnRows_
    RowCheck,    // index: drawnRows_
    RowAccept,   // index: drawnRows_
    RowDismiss,  // index: drawnRows_
    ToggleDone,
    Later,      // the undated items (以后)
    MonthStep,  // index: -1 / +1
    OpenDay,    // the month layer's selected day, in 日
    Retry,
    Page,  // index: -1 / +1
    // 现在 (TasksNow.cpp)
    NowDone,   // the card's thing
    NowFocus,  // start it / put it down
    NowSwap,   // another thing on the card
    NowUndo,
    NowCheck,  // index: now_.next
    NowOpen,   // index: now_.next, -1 = the card
    NowAsk,    // index: the answer (好 / 不用, or 今天做 / 以后再说 / 不做了)
  };
  struct Target {
    Rect rect;
    Kind kind = Kind::None;
    int index = 0;
  };
  // One line of the 日 layer's list.
  struct Item {
    enum class Type : uint8_t { Label, Row, DoneToggle, Later, Message };
    Type type = Type::Label;
    const planner::Row* row = nullptr;
    std::string text, hint;
    bool review = false;
  };
  // 现在: read from the device's table whenever it changes.
  struct NowView {
    std::vector<planner::Item> queue;  // today's open tasks, the one in progress first
    std::vector<planner::Item> next;   // the rows under the card: events ahead, then tasks
    std::vector<planner::Item> ask;    // what BoBo wants settled, one at a time
    int doneToday = 0;
    int left = 0;   // today's open tasks, the card's among them
    int asks = 0;   // questions waiting, the shown one among them
  };

  void buildNow();
  void actNow(const Target& target);
  void drawNowLayer(int top, int bottom);
  // The calendar layers' requests, made when one of them is first shown.
  void loadCalendar();

  void selectDay(const planner::Date& day);
  void loadDay();
  void loadMonths(bool force = false);
  void loadMonth(int slot, int year, int month, bool force);
  void parseDay();
  void parseMonth(int slot);
  void parseLater();
  const planner::CalendarDay* calendarDay(const planner::Date& date) const;
  void reloadAll();

  void handleTap(int x, int y);
  void activate(const Target& target);
  void act(const planner::Row& row, const char* op);
  void openRow(const planner::Row& row);
  void stepWeek(int direction);
  void stepMonth(int direction);
  void page(int direction);

  void drawSegments();
  void drawDayLayer(int top, int bottom);
  int drawWeekStrip(int top);
  int drawChips(int top);
  void buildItems(std::vector<Item>& items) const;
  int itemHeight(const Item& item) const;
  void drawItem(const Item& item, int y);
  void drawMonthLayer(int top, int bottom);
  void drawLoad(int cx, int y, const planner::CalendarDay* day) const;
  void drawRow(const planner::Row& row, int y, bool review);
  std::string dayLabel(const planner::Date& date) const;
  void addTarget(const Rect& rect, Kind kind, int index = 0, bool stop = true);

  Layer layer_ = Layer::Now;
  NowView now_;
  size_t pick_ = 0;  // 换一件: which of the queue is on the card
  // The thing last ticked, for 撤销.
  std::string undoId_, undoTitle_;
  // planner::tableRevision() / tableSyncs() this page last drew.
  uint32_t tableRevision_ = 0, tableSyncs_ = 0;
  bool calendarLoaded_ = false;
  // The planner day today (todayKnown_ = from the clock or the Today cache).
  planner::Date today_, selected_, shownMonth_;
  bool todayKnown_ = false;
  planner::OriginFilter filter_ = planner::OriginFilter::All;
  bool showDone_ = false;
  int scroll_ = 0;          // first list item of the 日 layer drawn
  int pageItems_ = 0;       // items the last draw fitted
  bool moreBelow_ = false;  // ... and some did not fit
  std::string notice_;

  PlannerFeed dayFeed_;
  PlannerFeed monthFeeds_[2];
  // The undated items (items?view=later, as the old 以后 tab): only their count here.
  PlannerFeed laterFeed_;
  int laterCount_ = 0;
  planner::DayView day_;
  std::unique_ptr<planner::CalendarMonth> months_[2];
  // Rows the last draw showed (targets index them); cleared when day_ changes.
  std::vector<const planner::Row*> drawnRows_;
  std::vector<Target> targets_;
  // targets_ the button cursor walks, in drawn order.
  std::vector<int> stops_;
  int cursor_ = 0;
  OptionPopup popup_;
  ButtonNavigator navigator_;
};
