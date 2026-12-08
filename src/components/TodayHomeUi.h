#pragma once

#include <GfxRenderer.h>

#include <array>
#include <string>
#include <vector>

#include "apps/AppRegistry.h"
#include "components/AppIconUi.h"
#include "components/themes/BaseTheme.h"
#include "planner/Planner.h"
#include "planner/TodayFocus.h"
#include "pomodoro/Pomodoro.h"

// A book on the Today page: the one being read, or one waiting on the shelf.
struct HomeBook {
  std::string title, author;
  std::string path;      // local file of a recent book (opens the reader), else empty
  std::string bookId;    // 微信读书 book id, else empty
  std::string coverBmp;  // cover of a local book without a 微信读书 id
  // A local EPUB's Home-size thumbnail: CrossPoint's "thumb_[HEIGHT].bmp" in its
  // reader cache, [HEIGHT] being the slot's height.
  // Built in the background when missing (HomeActivity::buildLocalCover).
  std::string coverThumb;
  int progress = -1;  // percent, -1 unknown
  // API 8: the app behind a 最近阅读 entry - the reading engine that last opened this local book,
  // or the app that put it on the home page (then path is "app:<id>/<key>", not a file).
  std::string app;
  std::string ref;  // what the app gets back when the entry is opened
};

// The 最近阅读 page, which is also the Today page and the sleep screen (Braun
// v2): the date in thin numerals with BoBo's
// greeting; a focus slot (正在读 / 先做这一件 / BoBo 早报·晚报 / 下一个日程,
// resolved by planner/TodayFocus from SETTINGS.todayFocus) that swipes through
// the other recent things (books, the task, the brief, a running 番茄钟), page
// 0 being the resolved focus; then a lower panel, stable across carousel pages,
// whose module is SETTINGS.todayLower: the schedule (today's focus stats, the
// 方格时钟 time grid, up to three agenda rows), the recent apps, the recent
// books or the 番茄钟 panel; and a footer to 胶囊仓 and 事项.
// Drawn straight to the renderer; taps are looked up in the targets the last
// draw recorded. While the page stays up, drawTick() repaints only the bands
// the clock moves (status strip, the focus timer, the time grid, the 番茄钟
// minutes).
class TodayHomeUi {
 public:
  enum class Plan : uint8_t { SignedOut, Loading, Offline, Failed, Ready };
  enum class HitKind : uint8_t {
    None,
    Book,          // index: books()
    OpenShelf,     // 微信读书
    FocusOpen,     // id: the item the slot shows
    FocusStart,    // id: start focusing (doing)
    FocusDone,     // id
    FocusPutDown,  // id: doing -> todo
    RowOpen,       // id: item detail
    ThreadOpen,    // id: the item's conversation with BoBo (its question, a row with turn = me)
    AskInbox,      // 待你回复: every question waiting for the user (the ask rows' count pill)
    RowCheck,      // id: done
    JobOpen,       // id: a BoBo job row (早报 / 晚报): its text
    CardOption,    // id: reminder card, key: its option
    SeeAll,        // 事项
    Capsules,      // 胶囊仓
    Journal,       // 手账 (the evening brief)
    Refresh,
    SignIn,
    App,         // id: an app to open (最近应用)
    OpenApps,    // 应用 tab
    PomoStart,   // 番茄钟: start the next phase
    PomoPause,
    PomoResume,
    PomoStop,
    PomoOpen,  // the 番茄钟 app
  };
  struct Hit {
    HitKind kind = HitKind::None;
    int index = 0;
    std::string id;   // row / card id the target acts on
    std::string key;  // card option key
  };
  struct PendingCover {
    std::string bookDir;  // a 微信读书 book: its card cover from cover.source.*
    int width = 0, height = 0;
    // A local EPUB: the book and the thumbnail to build at `height` (Job::LocalCovers).
    std::string bookPath, thumbPath;
    bool empty() const { return bookDir.empty() && bookPath.empty(); }
  };
  // Bands the clock moves while the page is up (drawTick).
  enum Band : uint8_t { BandClock = 1, BandTimer = 2, BandGrid = 4, BandPomo = 8 };
  // Carousel pages: page 0 (the resolved focus), up to 5 books, the task, the brief, the 番茄钟.
  static constexpr int kMaxPages = 9;

  explicit TodayHomeUi(GfxRenderer& renderer) : renderer(renderer) {}

  void setBooks(std::vector<HomeBook> books) { books_ = std::move(books); }
  const std::vector<HomeBook>& books() const { return books_; }
  // A Today is large: it moves in and is edited in place, never copied on a stack.
  void setToday(planner::Today&& today) { today_ = std::move(today); }
  planner::Today& today() { return today_; }
  void setPlan(const Plan plan) { plan_ = plan; }
  Plan plan() const { return plan_; }
  // A short line (an action's error) shown in the heading's sync slot.
  void setNotice(std::string notice) { notice_ = std::move(notice); }
  // Voice captures waiting for upload (voice::capsule::pendingCount()).
  void setPendingUploads(const int count) { pendingUploads_ = count; }
  // SETTINGS.todayFocus.
  void setFocusChoice(const uint8_t choice) { focusChoice_ = choice; }
  // SETTINGS.todayLower. Loads what the module draws from (the recent apps and
  // their icons from the registry and the SD card): call it from the loop task
  // or the sleep screen, never from a render.
  void setLower(uint8_t lower);
  uint8_t lower() const { return lower_; }
  // The carousel page the slot shows; out of range (the pages changed) = page 0.
  void setCarouselIndex(const int index) { carousel_ = index; }
  // Pages and the one shown at the last draw.
  int carouselCount() const { return pageCount_; }
  int carouselIndex() const { return shownPage_; }
  // Button boards: the stop under the cursor (see stopCount), -1 for none.
  void setSelected(const int index) { selected_ = index; }

  // The whole page, tab bar included. Asleep, a sleep notice takes the status strip.
  void draw(bool sleeping = false);
  // The bands whose content the clock moved since the last draw (0 = none).
  uint8_t dueBands() const;
  // Repaints `bands` over the last full draw (still in the framebuffer); false
  // when there is no awake draw to patch, so the caller draws the whole page.
  bool drawTick(uint8_t bands);

  Hit hitAt(int x, int y) const;
  // Long-press anywhere in the focus slot opens the mode picker.
  bool inFocusSlot(int x, int y) const;
  const Rect& focusSlot() const { return slotRect_; }
  // Long-press in the lower half opens its module picker; a button-board stop
  // in it does the same on a long Confirm.
  bool inLowerArea(int x, int y) const;
  bool stopInLower(int index) const;
  // Button boards walk these in order: the focus slot, the rows, the footer.
  int stopCount() const { return static_cast<int>(stops_.size()); }
  Hit stopHit(int index) const;
  // What the slot showed at the last draw.
  todayfocus::Mode focusMode() const { return mode_; }
  // The line the rows area showed instead of rows at the last draw: none (rows,
  // or a sign-in / sync message), a free day (今天没有安排…), tomorrow from
  // `upcoming` (all of today is in the slot), or 今天的事都在上面了.
  enum class RowsNote : uint8_t { None, FreeDay, Upcoming, AllAbove };
  RowsNote rowsNote() const { return rowsNote_; }

  // A card-size cover the last draw stood a thumbnail in for, if any.
  bool takePendingCover(PendingCover& out);

 private:
  struct Target {
    Rect rect;
    Hit hit;
  };
  struct Page {
    enum class Kind : uint8_t { Focus, Book, Task, Brief, Pomodoro } kind = Kind::Focus;
    int book = 0;  // Book: index in books_
  };
  struct RecentApp {
    apps::AppInfo app;
    appicon::Bitmap icon;
  };

  void layout();
  void drawDate(uint32_t now);
  void drawSlot(uint32_t now);
  void buildPages(const todayfocus::Signals& signals);
  // A focus mode's label and content; returns the slot's primary target.
  Hit drawMode(todayfocus::Mode mode, uint32_t now);
  int drawSlotLabel(const char* label, bool aiGlyph);
  void drawReading(int top, int book);
  void drawNoBook(int top);
  // The focus modes draw from `top` and return where their content ends.
  int drawTask(int top, uint32_t now);
  void drawTimer(uint32_t now);
  int drawBrief(int top);
  int drawNextEvent(int top, uint32_t now);
  void drawLower(uint32_t now);
  void drawSchedule(uint32_t now);
  void drawLowerApps();
  void drawLowerBooks();
  void drawLowerPomodoro();
  // The 番茄钟 block from top: state line, minutes, progress, pills. Returns its bottom.
  int drawPomoBlock(int top, int bottom, bool inSlot);
  // The part that changes each minute, inside a rect drawPomoBlock recorded.
  void drawPomoDynamic(const Rect& rect);
  void drawTomatoes(int right, int cy, int count);
  int lowerLabel(const char* label, const char* link, HitKind linkKind);
  void drawGrid(uint32_t now);
  void drawRows(int y);
  int drawMessage(const char* text, int y, HitKind action, const char* actionLabel);
  void drawFooter();
  void drawCover(const HomeBook& book, const Rect& rect);
  // Button boards (TodayHomeUiButtons.cpp): the six-zone page.
  void drawButtonHome(bool sleeping);
  void drawHomeCard(const Rect& r, const char* title, const char* aside, const char* keyLabel, char keyDir,
                    bool tabRight);
  void drawReadingNarrow(const Rect& inner);
  void drawHomeTiles(int top, int bottom);
  // One book's cover; exactSize asks for a local EPUB's slot-size thumbnail even
  // while the library grid's one stands in. True when the exact cover was drawn.
  bool drawBookCover(const HomeBook& book, const std::string& dir, const Rect& rect, bool exactSize);
  void addTarget(const Rect& rect, HitKind kind, int index = 0, const std::string& id = {},
                 const std::string& key = {});
  void addStop(const Rect& rect, const Hit& hit);
  // Pills along a line from x; returns the x after the last one.
  int pillAt(int x, int y, const char* label, bool solid, HitKind kind, const std::string& id);

  GfxRenderer& renderer;
  std::vector<HomeBook> books_;
  planner::Today today_;
  Plan plan_ = Plan::SignedOut;
  std::string notice_;
  int pendingUploads_ = 0;
  uint8_t focusChoice_ = 0;
  int selected_ = -1;
  std::vector<Target> targets_;
  std::vector<Target> stops_;
  std::vector<std::string> shown_;  // ids the focus slot shows (left out of the rows)
  PendingCover pending_;
  todayfocus::Mode mode_ = todayfocus::Mode::Reading;
  // The mode the slot draws (a carousel page may show another than mode_).
  todayfocus::Mode slotMode_ = todayfocus::Mode::Reading;
  RowsNote rowsNote_ = RowsNote::None;
  uint8_t lower_ = 0;
  std::vector<RecentApp> apps_;
  int carousel_ = 0;
  std::array<Page, kMaxPages> pages_{};
  int pageCount_ = 1, shownPage_ = 0;
  // 番茄钟 at the last draw: its snapshot, the minute rects (slot page, lower
  // panel) and the minutes they show.
  pomodoro::Snapshot pomo_;
  std::array<Rect, 2> pomoRects_;
  int pomoRectCount_ = 0;
  uint32_t drawnPomoMinutes_ = 0;

  // Geometry of the last draw.
  int side_ = 0, right_ = 0;
  int dateTop_ = 0, dateRule_ = 0, lowerRule_ = 0, footerRule_ = 0;
  // Where the slot's content ends (above the page dots when there are pages).
  int slotBottom_ = 0;
  Rect slotRect_, gridRect_, timerRect_;
  int gridY_ = 0;
  bool hasGrid_ = false, hasTimer_ = false;
  // What the clock showed at the last draw (epoch minute, planner-day quarter).
  uint32_t drawnMinute_ = 0;
  int drawnQuarter_ = -1;
  bool awakeDraw_ = false;
};
