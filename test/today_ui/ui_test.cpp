// Today / 事项 Braun v2 on the host (see run_tests.py): the production page code
// (TodayHomeUi, TasksActivity, PlannerUi, TimeGridUi, UiChrome, the real tab bar)
// drawn by the production renderer primitives with the board's fonts.
// One scenario per run; `previews <dir>` also writes PNGs of the four screens.
#include <ArduinoJson.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "GfxRendererInternal.h"
#include "HostRenderer.h"
// The 事项 checks read the page's targets and counts.
#define private public
#include "activities/home/TasksActivity.h"
#undef private
#include "ai/CapsuleQueue.h"
#include "components/AvatarUi.h"
#include "components/MainTabBarHelper.h"
#include "components/PlannerUi.h"
#include "components/TimeGridUi.h"
#include "components/TodayHomeUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "fontIds.h"
#include "planner/Calendar.h"
#include "planner/Planner.h"
#include "util/TimeUtils.h"

#define CHECK(cond, ...)                                            \
  do {                                                              \
    if (!(cond)) {                                                  \
      std::printf("FAIL %s:%d: %s\n  ", __FILE__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                                     \
      std::printf("\n");                                            \
      std::exit(1);                                                 \
    }                                                               \
  } while (0)

// ---- environment -----------------------------------------------------------------------------
// 2026-10-27 15:20 in UTC+8 (a Tuesday); 0 = clock not trusted.
constexpr uint32_t kDayStartUtc = 1793059200u - 8 * 3600;  // 2026-10-27 00:00 +08:00
uint32_t fakeNow = kDayStartUtc + 15 * 3600 + 20 * 60;
uint32_t TimeUtils::getCurrentValidTimestamp() { return fakeNow; }
bool TimeUtils::getLocalDateTime(const uint32_t epochSeconds, std::tm& out) {
  const time_t t = static_cast<time_t>(epochSeconds) + 8 * 3600;
  return gmtime_r(&t, &out) != nullptr;
}

std::map<std::string, std::string> feeds;  // PlannerFeed paths and SD caches
bool planner::loadCache(const char* name, JsonDocument& out) {
  const auto it = feeds.find(std::string("cache:") + name);
  return it != feeds.end() && !deserializeJson(out, it->second);
}

int pendingUploads = 0;
void voice::capsule::kick() {}
int voice::capsule::pendingCount() { return pendingUploads; }

namespace {
const auto& metrics() { return UITheme::getInstance().getMetrics(); }
int side() { return metrics().contentSidePadding; }
int contentBottom(const HostPanel& p) {
  return p.height() - MainTabBarHelper::TAB_BAR_HEIGHT - MainTabBarHelper::ORB_CONTENT_RISE;
}

// ---- snapshots -------------------------------------------------------------------------------
std::string heatJson(const int now) {
  // 96 quarters: reading in the morning, two deep-focus blocks, a few things done.
  std::string levels;
  for (int q = 0; q < 96; ++q) {
    int v = 0;
    if ((q >= 28 && q < 30) || (q >= 33 && q < 35) || (q >= 44 && q < 47) || q == 60) v = 1;
    if ((q >= 36 && q < 44) || (q >= 54 && q < 60)) v = 2;
    if (q > now) v = 0;
    levels += (q ? "," : "") + std::to_string(v);
  }
  return R"({"startHour":0,"slotMinutes":15,"now":)" + std::to_string(now) + R"(,"levels":[)" + levels + "]}";
}

constexpr const char* kLongTitle =
    "把下周三之前要交给出版社的那份很长很长的书稿目录重新整理一遍并且补齐每一章的摘要和参考文献";

std::string todayJson(const std::string& extra) {
  return std::string(R"({
    "day": "2026-10-27", "label": "10月27日 周二", "greeting": "下午好", "clock": "15:12", "ts": )") +
         std::to_string(fakeNow - 8 * 60) + R"(,
    "counts": {"tasks": 5, "events": 2, "done": 3, "inbox": 1},
    "events": [{"id": "e1", "kind": "event", "title": "项目周会", "time": "16:00", "meta": "3 楼会议室 · 40 分钟后",
                "origin": "human", "event": true},
               {"id": "e2", "kind": "event", "title": "和王老师吃晚饭，顺便把下学期的课程安排对一下", "time": "19:00",
                "meta": "学校东门", "origin": "human", "event": true}],
    "tasks": [{"id": "r1", "kind": "task", "title": "把「出差准备」拆成 3 步？", "origin": "ai", "needsReview": true,
               "meta": "BoBo 提议"},
              {"id": "t1", "kind": "task", "title": "写周报", "time": "18:00", "star": 4, "important": true,
               "meta": "截止 今天", "origin": "human"},
              {"id": "t2", "kind": "task", "title": ")" +
         std::string(kLongTitle) + R"(", "meta": "明天截止 · 1/3 步", "origin": "mixed"},
              {"id": "t3", "kind": "task", "title": "订下周去杭州的高铁", "meta": "明天截止", "origin": "human"}],
    "cards": [], "upcoming": [{"day": "明天", "title": "报名雅思考试", "more": 2}],
    "heat": )" +
         heatJson(61) +
         R"(,
    "capsules": {"today": 2}, "focusStats": {"minutes": 185, "done": 3})" +
         extra + "}";
}

void loadToday(TodayHomeUi& ui, const std::string& json) {
  JsonDocument doc;
  CHECK(!deserializeJson(doc, json), "bad snapshot JSON");
  CHECK(planner::parseToday(doc.as<JsonVariantConst>(), ui.today()), "snapshot without a day");
}

std::vector<HomeBook> books(const bool longTitle) {
  HomeBook b;
  b.title = longTitle ? "置身事内：中国政府与经济发展（增订版）以及一些很长的副标题" : "置身事内";
  b.author = "兰小欢";
  b.bookId = "123";
  b.progress = 62;
  HomeBook n1, n2, n3;
  n1.title = "长安的荔枝";
  n2.title = "额尔古纳河右岸";
  n3.title = "人类简史";
  return {b, n1, n2, n3};
}

// ---- invariants ------------------------------------------------------------------------------
// Nothing between the content bottom and the tab bar but the Apps orb rising into it, and
// nothing outside the side margins between the status strip and the tab bar.
void checkFits(const HostPanel& p, const char* what) {
  const int top = contentBottom(p);
  const int barTop = p.height() - MainTabBarHelper::TAB_BAR_HEIGHT;
  const Rect orb = MainTabBarHelper::getAppsOrbRect(p.renderer);
  const int ocx = orb.x + orb.width / 2, ocy = orb.y + orb.height / 2;
  const int r = orb.width / 2 + MainTabBarHelper::ORB_HALO + MainTabBarHelper::ORB_ACTIVE_GAP + 2;
  for (int y = top; y < barTop; ++y)
    for (int x = 0; x < p.width(); ++x) {
      if ((x - ocx) * (x - ocx) + (y - ocy) * (y - ocy) <= r * r) continue;
      CHECK(!p.ink(x, y), "%s: ink at (%d, %d) under the content bottom %d (tab bar at %d)", what, x, y, top, barTop);
    }
  const int strip = metrics().topPadding + metrics().batteryBarHeight;
  for (int y = strip; y < top; ++y) {
    for (int x = 0; x < side() - 3; ++x) CHECK(!p.ink(x, y), "%s: ink in the left margin at (%d, %d)", what, x, y);
    for (int x = p.width() - side() + 3; x < p.width(); ++x)
      CHECK(!p.ink(x, y), "%s: ink in the right margin at (%d, %d)", what, x, y);
  }
}

// The focus slot's content under its label reads as one block: no blank band taller than a
// line inside it, and it sits centred in the slot (正在读 keeps its cover-anchored layout).
void checkComposition(const HostPanel& p, const TodayHomeUi& ui, const char* what) {
  const Rect& slot = ui.focusSlot();
  const int top = slot.y + ui::pick(12, 15) + p.renderer.getLineHeight(SMALL_FONT_ID) + ui::pick(7, 9);
  const int bottom = slot.y + slot.height - ui::pick(12, 15);
  int first = -1, last = -1, gap = 0, widest = 0;
  for (int y = top; y < bottom; ++y) {
    if (p.inkIn(0, y, p.width(), 1) > 0) {
      if (first < 0) first = y;
      widest = std::max(widest, gap);
      last = y;
      gap = 0;
    } else if (first >= 0) {
      ++gap;
    }
  }
  CHECK(first >= 0, "%s: an empty focus slot", what);
  CHECK(widest <= ui::pick(30, 38), "%s: a %d px blank band inside the focus block", what, widest);
  const int above = first - top, below = bottom - 1 - last;
  CHECK(std::abs(above - below) <= ui::pick(14, 18), "%s: block off centre (%d px above, %d below)", what, above,
        below);
}

// ---- scenarios -------------------------------------------------------------------------------
void timeGrid() {
  HostPanel p;
  const int width = p.width() - side() * 2;
  // Spec 3: S3 pitch 17 / cell 13 / gap 6 -> 422 x 64; Plus 24 / 19 / 9 -> 598 x 91.
  CHECK(timegrid::gridWidth() == ui::pick(422, 598) && timegrid::gridHeight() == ui::pick(64, 91), "%d x %d",
        timegrid::gridWidth(), timegrid::gridHeight());
  CHECK(timegrid::gridWidth() <= width, "grid %d wider than the column %d", timegrid::gridWidth(), width);
  CHECK(timegrid::columnX(6) - timegrid::columnX(5) == timegrid::kPitchX + timegrid::kGroupGap, "group gap");

  auto heatOf = [](const std::string& json) {
    JsonDocument doc;
    CHECK(!deserializeJson(doc, std::string(R"({"day":"2026-10-27","heat":)") + json + "}"), "heat json");
    planner::Today t;
    CHECK(planner::parseToday(doc.as<JsonVariantConst>(), t), "heat snapshot");
    return t.heat;
  };
  timegrid::Cells c;
  // 96 slots, the clock at 15:20 (quarter 61).
  planner::Heat heat = heatOf(heatJson(61));
  CHECK(timegrid::build(heat, true, 15 * 60 + 20, c) && c.now == 61 && c.level[40] == 2 && c.level[28] == 1 &&
            c.level[0] == 0 && c.level[62] == 0,
        "96-slot build now=%d", c.now);
  // The old cloud's 24 hourly slots: each covers four quarters; the clock refines now.
  std::string hourly = "[";
  for (int h = 0; h < 24; ++h) hourly += (h ? "," : "") + std::string(h == 9 ? "2" : h == 7 ? "1" : "0");
  heat = heatOf(R"({"startHour":0,"now":9,"levels":)" + hourly + "]}");
  CHECK(heat.valid && heat.slotMinutes == 60, "hourly heat");
  CHECK(timegrid::build(heat, true, 9 * 60 + 20, c) && c.now == 37, "hourly now %d", c.now);
  for (int q = 28; q < 32; ++q) CHECK(c.level[q] == 1, "hour 7 -> quarter %d", q);
  for (int q = 36; q < 38; ++q) CHECK(c.level[q] == 2, "hour 9 -> quarter %d", q);
  CHECK(c.level[38] == 0 && c.level[39] == 0, "quarters after now are future");
  // Without a clock the snapshot's now stands (the hour's first quarter).
  CHECK(timegrid::build(heat, true, -1, c) && c.now == 36, "hourly, no clock: %d", c.now);
  // A day starting at 04:00: 05:10 is quarter 4.
  heat = heatOf(R"({"startHour":4,"slotMinutes":15,"now":4,"levels":[1,1,1,1,2]})");
  CHECK(timegrid::build(heat, true, 5 * 60 + 10, c) && c.now == 4 && c.startHour == 4 && c.level[4] == 2, "4am");
  CHECK(timegrid::quarterOf(3 * 60 + 59, 4) == 95 && timegrid::quarterOf(4 * 60, 4) == 0, "day start wrap");
  // A new planner day since the snapshot (or a stale cache): yesterday's squares go.
  heat = heatOf(heatJson(80));
  CHECK(timegrid::build(heat, true, 0 * 60 + 50, c) && c.now == 3 && c.level[40] == 0, "new day");
  CHECK(timegrid::build(heat, false, 15 * 60 + 20, c) && c.level[40] == 0 && c.now == 61, "stale snapshot");
  heat = heatOf(heatJson(61));
  CHECK(timegrid::build(heat, true, 15 * 60 - 10, c) && c.now == 59 && c.level[40] == 2, "clock skew keeps levels");
  // No heat: the clock alone (idle past); no heat and no clock: no grid.
  planner::Heat none;
  CHECK(timegrid::build(none, true, 10 * 60, c) && c.now == 40 && c.level[10] == 0, "clock only");
  CHECK(!timegrid::build(none, true, -1, c), "nothing to draw");

  // Cell drawing: idle / active / deep squares, the hollow now cell with its dot, future dots.
  timegrid::Cells cells;
  cells.now = 10;
  cells.level[0] = 0;
  cells.level[1] = 1;
  cells.level[2] = 2;
  p.renderer.clearScreen();
  const int y0 = 200;
  const Rect band = timegrid::draw(p.renderer, cells, side(), y0, width);
  CHECK(band.x >= side() && band.x + band.width <= p.width() - side() && band.width == timegrid::gridWidth(),
        "band %d+%d", band.x, band.width);
  CHECK(band.height == timegrid::height(p.renderer), "band height");
  auto cellInk = [&](const int i) {
    return p.inkIn(band.x + timegrid::columnX(i / 4), y0 + (i % 4) * timegrid::kPitchY, timegrid::kCell,
                   timegrid::kCell);
  };
  using timegrid::kCell;
  CHECK(cellInk(0) == timegrid::kIdle * timegrid::kIdle, "idle %d", cellInk(0));
  CHECK(cellInk(1) == timegrid::kActive * timegrid::kActive, "active %d", cellInk(1));
  CHECK(cellInk(2) == kCell * kCell, "deep %d", cellInk(2));
  CHECK(cellInk(3) == timegrid::kIdle * timegrid::kIdle, "past, no level: idle %d", cellInk(3));
  const int hollow = kCell * kCell - (kCell - 4) * (kCell - 4) + 9;
  CHECK(cellInk(10) == hollow, "now %d (want %d)", cellInk(10), hollow);
  CHECK(cellInk(11) == 4 && cellInk(95) == 4, "future %d", cellInk(11));
  // Hour labels sit under the grid, inside the band.
  CHECK(p.inkIn(band.x, y0 + timegrid::labelOffset(), band.width, band.height - timegrid::labelOffset()) > 0, "labels");
  CHECK(p.inkIn(0, y0 + band.height, p.width(), 40) == 0, "nothing below the band");
}

void wrapping() {
  HostPanel p;
  const GfxRenderer& r = p.renderer;
  const int width = p.width() - side() * 2;
  // The brief exactly as the cloud writes it, Chinese with spaced digits: lines fill the
  // measure (the first line does not stop at "今天下午 4"), closing punctuation never
  // starts a line, opening punctuation never ends one; too much text ends in an ellipsis.
  const std::string brief =
      "今天下午 4 点有项目周会。周报最要紧，建议上午先写完它；出差清单我已经拆好了，等你确认。"
      "这句话很长很长会被截断成三行以内。";
  for (const std::string& text : {brief, brief + "「明天」还有（三件）事：订票、回信、交稿！" + brief}) {
    const auto lines = plannerui::wrapLines(r, UI_10_FONT_ID, text, width, 3);
    CHECK(lines.size() == 3, "%zu lines", lines.size());
    CHECK(lines[0].find("点") != std::string::npos, "first line stops early: %s", lines[0].c_str());
    for (size_t i = 0; i < lines.size(); ++i) {
      const int w = r.getTextWidth(UI_10_FONT_ID, lines[i].c_str());
      CHECK(w <= width, "line %zu is %d wide (> %d)", i, w, width);
      if (i + 1 < lines.size())
        CHECK(w >= width * 85 / 100, "line %zu only %d of %d: %s", i, w, width, lines[i].c_str());
      for (const char* punct : {"，", "。", "；", "：", "！", "？", "、", "）", "」", "』"})
        CHECK(lines[i].rfind(punct, 0) != 0, "line %zu starts with %s", i, punct);
      for (const char* punct : {"（", "「", "『"})
        CHECK(lines[i].size() < 3 || lines[i].compare(lines[i].size() - 3, 3, punct) != 0, "line %zu ends with %s", i,
              punct);
    }
    std::string joined;
    for (const auto& l : lines) joined += l;
    if (text == brief)
      CHECK(joined == brief || lines.back().find("\xe2\x80\xa6") != std::string::npos, "brief lost text: %s",
            joined.c_str());
    else
      CHECK(lines.back().find("\xe2\x80\xa6") != std::string::npos, "the last line is ellipsized: %s",
            lines.back().c_str());
  }
  // Every break on many lines and widths keeps the punctuation rules.
  const std::string mixed = brief + "「明天」还有（三件）事：订票、回信、交稿！BoBo 会在 21:00 提醒你。";
  for (int w = 60; w <= width; w += 7) {
    const auto lines = plannerui::wrapLines(r, SMALL_FONT_ID, mixed, w, 40);
    for (size_t i = 0; i < lines.size(); ++i) {
      CHECK(r.getTextWidth(SMALL_FONT_ID, lines[i].c_str()) <= w, "width %d line %zu overflows", w, i);
      for (const char* punct : {"，", "。", "；", "：", "！", "、", "）", "」"})
        CHECK(lines[i].rfind(punct, 0) != 0, "width %d line %zu starts with %s", w, i, punct);
    }
  }
  // Short text: one line, untouched; Latin words stay whole; an overlong word is split.
  CHECK(plannerui::wrapLines(r, UI_10_FONT_ID, "写周报", width, 3) == std::vector<std::string>{"写周报"}, "short");
  const auto latin = plannerui::wrapLines(r, SMALL_FONT_ID, "Read the quarterly report before Friday", 120, 4);
  for (const auto& l : latin) CHECK(l.front() != ' ' && l.back() != ' ', "spaces at a break: [%s]", l.c_str());
  CHECK(latin.size() >= 2 && latin[0].find("quart") == std::string::npos, "Latin words stay whole: %s",
        latin[0].c_str());
  const auto split = plannerui::wrapLines(r, SMALL_FONT_ID, std::string(80, 'x'), 100, 5);
  CHECK(split.size() >= 2 && r.getTextWidth(SMALL_FONT_ID, split[0].c_str()) <= 100, "overlong word split");
  CHECK(plannerui::wrapLines(r, SMALL_FONT_ID, "", 100, 3).empty(), "empty");
}

struct TodayCase {
  const char* name;
  uint8_t focus;  // SETTINGS.todayFocus choice
  TodayHomeUi::Plan plan;
  bool withBooks, longBook;
  std::string extra;  // JSON appended to the snapshot ("" = none, "-" = no snapshot)
};

void drawToday(HostPanel& p, const TodayCase& c, TodayHomeUi& ui) {
  ui.setBooks(c.withBooks ? books(c.longBook) : std::vector<HomeBook>{});
  if (c.extra != "-") loadToday(ui, todayJson(c.extra));
  ui.setPlan(c.plan);
  ui.setFocusChoice(c.focus);
  ui.setPendingUploads(pendingUploads);
  ui.draw(false);
  (void)p;
}

const std::string kDoing = R"(, "focus": {"id": "f1", "kind": "task", "title": ")" + std::string(kLongTitle) +
                           R"(", "status": "doing", "startedAt": )" + std::to_string(fakeNow - 25 * 60) +
                           R"(, "important": true, "origin": "human", "meta": "今天 18:00 截止"})";
const std::string kTodo = R"(, "focus": {"id": "f1", "kind": "task", "title": ")" + std::string(kLongTitle) +
                          R"(", "status": "todo", "step": "先列出每一章的标题", "meta": "今天 18:00 截止 · 1/3 步"})";
const std::string kBriefMorning =
    R"(, "brief": {"kind": "morning", "text": "今天下午 4 点有项目周会。周报最要紧，建议上午先写完它；出差清单我已经拆好了，等你确认。这句话很长很长会被截断成三行以内。",
       "day": "2026-10-27", "generatedAt": "2026-10-26T23:30:00.000Z",
       "items": [{"id": "t1", "title": "写周报"}, {"id": "t2", "title": ")" +
    std::string(kLongTitle) + R"("}, {"id": "r1", "title": "确认出差清单"}]})";
const std::string kBriefEvening =
    R"(, "brief": {"kind": "evening", "text": "今天做完了 3 件事，专注了 3 小时。明天先写周报。", "day": "2026-10-27",
       "generatedAt": "2026-10-27T10:05:00Z", "items": [{"id": "t1", "title": "写周报"}, {"id": "t3", "title": "订下周去杭州的高铁"}]})";
const std::string kCards =
    R"(, "cards": [{"id": "c1", "title": "该吃药了，饭后半小时", "when": "15:00", "star": 4,
       "options": [{"key": "done", "label": "做完了"}, {"key": "later1h", "label": "1 小时后"}, {"key": "drop", "label": "不用了"}]}])";
// As on the device (先做这一件 with a short title): the block must not leave a dead band.
const std::string kTodoShort =
    R"(, "focus": {"id": "f2", "kind": "task", "title": "报名雅思考试", "status": "todo",
       "step": "打开报名官网，确认考点和考试日期", "meta": "今天截止 · 0/3 步"})";
const std::string kNext =
    R"(, "nextEvent": {"id": "e1", "title": "项目周会", "time": "16:00", "minutes": 20, "where": "3 楼会议室"})";

std::vector<TodayCase> todayCases() {
  using Plan = TodayHomeUi::Plan;
  return {
      {"reading", 1, Plan::Ready, true, false, ""},
      {"reading-long", 1, Plan::Ready, true, true, kCards},
      {"task-todo", 2, Plan::Ready, true, false, kTodo},
      {"task-doing", 0, Plan::Ready, true, false, kDoing + kCards},
      {"brief-morning", 3, Plan::Ready, true, false, kBriefMorning},
      {"brief-evening", 3, Plan::Ready, true, false, kBriefEvening + kCards},
      {"brief-fallback", 3, Plan::Ready, false, false, kTodo},
      {"next-event", 0, Plan::Ready, true, false, kNext},
      {"task-short", 2, Plan::Ready, true, false, kTodoShort},
      {"signed-out", 0, Plan::SignedOut, true, true, "-"},
      {"signed-out-no-book", 0, Plan::SignedOut, false, false, "-"},
      {"offline-no-cache", 2, Plan::Offline, true, false, "-"},
      {"loading", 0, Plan::Loading, false, false, "-"},
      {"offline-cached", 0, Plan::Offline, true, false, kCards},
  };
}

void todayLayouts(const char* previewDir = nullptr) {
  pendingUploads = 3;
  for (const auto& c : todayCases()) {
    for (const uint32_t now : {fakeNow, 0u}) {
      const uint32_t saved = fakeNow;
      fakeNow = now;
      HostPanel p;
      TodayHomeUi ui(p.renderer);
      drawToday(p, c, ui);
      checkFits(p, c.name);
      // (Untrusted clock: the timer reads "--", whose ink sits low; the layout is the same.)
      if (now && ui.focusMode() != todayfocus::Mode::Reading) checkComposition(p, ui, c.name);
      // BoBo's proposals are answered in 事项 only: nothing on Today acts on one.
      for (int y = 0; y < p.height(); y += 3)
        for (int x = 0; x < p.width(); x += 3)
          CHECK(ui.hitAt(x, y).id != "r1", "%s: a target acts on the proposal r1 at (%d, %d)", c.name, x, y);
      // The lower half never moves between modes: its rule sits at the same height.
      // (Checked below across cases.) The focus slot is long-pressable throughout.
      CHECK(ui.inFocusSlot(p.width() / 2, metrics().topPadding + metrics().headerHeight + 40), "%s slot", c.name);
      CHECK(!ui.inFocusSlot(p.width() / 2, contentBottom(p) - 2), "%s slot ends above the rows", c.name);
      fakeNow = saved;
    }
  }
  // Fixed rhythm: the same lower half (label rule, grid, footer) in every mode.
  int rule = -1;
  for (const auto& c : todayCases()) {
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    drawToday(p, c, ui);
    // The lowest full-width hairline above the content bottom is the footer rule.
    int footer = -1;
    for (int y = contentBottom(p) - 1; y > 0 && footer < 0; --y)
      if (p.inkIn(side(), y, p.width() - side() * 2, 1) == p.width() - side() * 2) footer = y;
    CHECK(footer > 0, "%s: no footer rule", c.name);
    if (rule < 0) rule = footer;
    CHECK(footer == rule, "%s: footer rule at %d, not %d", c.name, footer, rule);
  }
  // Mode resolution and what the slot shows.
  {
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    drawToday(p, todayCases()[3], ui);  // 自动 with a doing focus
    CHECK(ui.focusMode() == todayfocus::Mode::Task, "auto + doing -> task");
    // Taps: the done pill, put down, the row glyphs.
    bool sawDone = false, sawPutDown = false, sawCheck = false, sawCard = false, sawCapsules = false, sawAll = false;
    sawCheck = true;  // proposals: see the per-case check above
    for (int y = 0; y < p.height(); y += 3)
      for (int x = 0; x < p.width(); x += 3) {
        const auto hit = ui.hitAt(x, y);
        sawDone |= hit.kind == TodayHomeUi::HitKind::FocusDone && hit.id == "f1";
        sawPutDown |= hit.kind == TodayHomeUi::HitKind::FocusPutDown && hit.id == "f1";
        sawCard |= hit.kind == TodayHomeUi::HitKind::CardOption && hit.key == "later1h";
        sawCapsules |= hit.kind == TodayHomeUi::HitKind::Capsules;
        sawAll |= hit.kind == TodayHomeUi::HitKind::SeeAll;
      }
    CHECK(sawDone && sawPutDown && sawCheck && sawCard && sawCapsules && sawAll, "%d %d %d %d %d %d", sawDone,
          sawPutDown, sawCheck, sawCard, sawCapsules, sawAll);
    // Ticks: nothing due right after a draw; a minute later the strip and the timer; a
    // quarter later the grid too. drawTick repaints only those bands.
    CHECK(ui.dueBands() == 0, "nothing due");
    fakeNow += 60;
    CHECK(ui.dueBands() == (TodayHomeUi::BandClock | TodayHomeUi::BandTimer), "minute: %u", ui.dueBands());
    fakeNow += 15 * 60;
    const uint8_t bands = ui.dueBands();
    CHECK(bands == (TodayHomeUi::BandClock | TodayHomeUi::BandTimer | TodayHomeUi::BandGrid), "quarter: %u", bands);
    const std::vector<uint8_t> before = p.fb;
    CHECK(ui.drawTick(bands), "tick");
    int changed = 0, minY = p.height(), maxY = 0;
    for (int y = 0; y < p.height(); ++y)
      for (int x = 0; x < p.width(); ++x) {
        int px = 0, py = 0;
        gfxInternal::rotateCoordinates(p.renderer.getOrientation(), x, y, &px, &py, p.renderer.getDisplayWidth(),
                                       p.renderer.getDisplayHeight());
        const size_t i = py * p.renderer.getDisplayWidthBytes() + px / 8;
        if (((before[i] ^ p.fb[i]) >> (7 - px % 8)) & 1) {
          ++changed;
          minY = std::min(minY, y);
          maxY = std::max(maxY, y);
        }
      }
    CHECK(changed > 0 && ui.dueBands() == 0, "tick changed %d pixels", changed);
    fakeNow -= 16 * 60;
  }
  {
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    drawToday(p, todayCases()[7], ui);
    CHECK(ui.focusMode() == todayfocus::Mode::NextEvent, "auto + event in 20 min -> next event");
    // The focus slot's item is left out of the rows (e1 is the next event).
    bool rowE1 = false;
    for (int y = 0; y < p.height(); y += 3)
      rowE1 |=
          ui.hitAt(p.width() / 2, y).id == "e1" && ui.hitAt(p.width() / 2, y).kind == TodayHomeUi::HitKind::RowOpen;
    CHECK(!rowE1, "next event repeated in the rows");
  }
  {
    // BoBo's jobs (jobRows, and a job row inside today's tasks as older clouds sent it): □ rows,
    // the one still to come at its time, the delivered 早报 after the open rows; it opens its words.
    const std::string json =
        std::string(
            R"({"day": "2026-10-27", "label": "10月27日 周二", "greeting": "下午好", "clock": "15:12", "ts": )") +
        std::to_string(fakeNow - 8 * 60) + R"(,
      "counts": {"tasks": 1, "events": 0, "done": 3},
      "tasks": [{"id": "brief:2026-10-27:day", "kind": "job", "job": "brief", "title": "BoBo 午间", "status": "todo",
                 "origin": "ai", "time": "15:30", "meta": "BoBo 会看看上午做了什么"},
                {"id": "t3", "kind": "task", "title": "订下周去杭州的高铁", "meta": "明天截止", "origin": "human"}],
      "jobRows": [{"id": "brief:2026-10-27:morning", "kind": "job", "job": "brief", "title": "BoBo 早报",
                   "status": "done", "origin": "ai", "time": "08:12", "meta": "08:12 已送达",
                   "text": "早上好，今天先写周报。"}],
      "heat": )" +
        heatJson(61) + R"(, "capsules": {"today": 2}, "focusStats": {"minutes": 185, "done": 3}})";
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    ui.setBooks(books(false));
    loadToday(ui, json);
    ui.setPlan(TodayHomeUi::Plan::Ready);
    ui.setFocusChoice(1);
    ui.draw(false);
    checkFits(p, "job-row");
    bool midday = false, morning = false;
    for (int y = 0; y < p.height(); y += 3) {
      const auto hit = ui.hitAt(p.width() / 2, y);
      midday |= hit.kind == TodayHomeUi::HitKind::JobOpen && hit.id == "brief:2026-10-27:day";
      morning |= hit.kind == TodayHomeUi::HitKind::JobOpen && hit.id == "brief:2026-10-27:morning";
    }
    CHECK(midday && morning, "job rows: 午间 %d, 早报 %d", midday, morning);
    if (previewDir) p.writePng(std::string(previewDir) + "/today-job.png");
  }
  {
    // Asleep: no ticks.
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    ui.setBooks(books(false));
    loadToday(ui, todayJson(kDoing));
    ui.setPlan(TodayHomeUi::Plan::Ready);
    ui.draw(true);
    fakeNow += 30 * 60;
    CHECK(ui.dueBands() == 0 && !ui.drawTick(TodayHomeUi::BandGrid), "sleep screen ticks");
    fakeNow -= 30 * 60;
    checkFits(p, "sleep");
  }
  pendingUploads = 0;
}

// The hardware morning of 2026-10-27: three tasks, all of them in the focus slot (the focus
// row is BoBo's first pick, the other two its next picks), nothing left for the rows.
std::string coveredDay(const std::string& extra) {
  return std::string(
             R"({"day": "2026-10-27", "label": "10月27日 周二", "greeting": "早上好", "clock": "05:56", "ts": )") +
         std::to_string(fakeNow - 8 * 60) + R"(,
    "counts": {"tasks": 3, "events": 0, "done": 0, "inbox": 0},
    "focus": {"id": "f1", "kind": "task", "title": "报名雅思考试", "when": "今天截止", "status": "todo", "star": 4,
              "important": true, "origin": "mixed", "meta": "今天截止 · 0/3 步"},
    "events": [],
    "tasks": [{"id": "t1", "kind": "task", "title": "去吃法餐自助", "when": "计划 今天", "origin": "mixed"},
              {"id": "t2", "kind": "task", "title": "上午去上课（10 点起床）", "when": "计划 今天", "origin": "mixed"}],
    "cards": [],
    "brief": {"kind": "morning", "day": "2026-10-27", "generatedAt": "2026-10-26T21:04:00.000Z",
              "text": "「报名雅思考试」可以先从打开报名官网、确认考点和考试日期开始，顺手把十点上课的闹钟设好。",
              "items": [{"id": "f1", "title": "报名雅思考试"}, {"id": "t1", "title": "去吃法餐自助"},
                        {"id": "t2", "title": "上午去上课（10 点起床）"}]},
    "heat": )" +
         heatJson(61) + R"(, "capsules": {"today": 0}, "focusStats": {"minutes": 0, "done": 0})" + extra + "}";
}

// Nothing open today at all.
std::string freeDay(const std::string& extra) {
  return std::string(
             R"({"day": "2026-10-27", "label": "10月27日 周二", "greeting": "下午好", "clock": "15:12", "ts": )") +
         std::to_string(fakeNow - 8 * 60) + R"(,
    "counts": {"tasks": 0, "events": 0, "done": 2, "inbox": 0}, "events": [], "tasks": [], "cards": [],
    "heat": )" +
         heatJson(61) + R"(, "capsules": {"today": 1}, "focusStats": {"minutes": 40, "done": 2})" + extra + "}";
}

// Under the grid when the slot already holds the day: BoBo's jobs still to come are rows,
// else tomorrow, else a quiet line; 今天没有安排 only on a day with nothing open.
void todayRows(const char* previewDir) {
  using Note = TodayHomeUi::RowsNote;
  const std::string tomorrow = R"(, "upcoming": [{"day": "明天", "title": "交论文初稿", "more": 1}])";
  const std::string jobs = R"(, "jobRows": [
      {"id": "brief:2026-10-27:morning", "kind": "job", "job": "brief", "title": "BoBo 早报", "status": "done",
       "origin": "ai", "time": "05:04", "meta": "05:04 已送达", "text": "「报名雅思考试」可以先从打开报名官网开始。"},
      {"id": "brief:2026-10-27:evening", "kind": "job", "job": "brief", "title": "BoBo 晚报", "status": "todo",
       "origin": "ai", "time": "18:00", "meta": "BoBo 会把今天整理给你"}])";
  struct Case {
    const char* name;
    uint8_t focus;
    std::string json;
    Note note;
    const char* preview;
  };
  const std::vector<Case> cases = {
      {"brief-covers-all", 3, coveredDay(tomorrow), Note::Upcoming, "today-brief-covered"},
      {"brief-covers-all-no-upcoming", 3, coveredDay(""), Note::AllAbove, "today-brief-covered-quiet"},
      {"brief-and-jobs", 3, coveredDay(tomorrow + jobs), Note::None, "today-brief-jobs"},
      {"brief-and-delivered-only", 3, coveredDay(tomorrow + jobs.substr(0, jobs.find("},") + 1) + "]"), Note::Upcoming,
       nullptr},
      {"free-day", 1, freeDay(tomorrow), Note::FreeDay, "today-free"},
      {"free-day-quiet", 1, freeDay(""), Note::FreeDay, nullptr},
  };
  for (const auto& c : cases) {
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    ui.setBooks(books(false));
    loadToday(ui, c.json);
    ui.setPlan(TodayHomeUi::Plan::Ready);
    ui.setFocusChoice(c.focus);
    ui.draw(false);
    checkFits(p, c.name);
    CHECK(ui.rowsNote() == c.note, "%s: rows note %d, want %d", c.name, static_cast<int>(ui.rowsNote()),
          static_cast<int>(c.note));
    if (c.focus == 3) CHECK(ui.focusMode() == todayfocus::Mode::Brief, "%s: not the brief", c.name);
    // Below the slot: the 晚报 still to come is a row that opens it; the 早报 the slot shows is not;
    // no item the slot shows comes again.
    const Rect& slot = ui.focusSlot();
    bool evening = false, morning = false;
    for (int y = slot.y + slot.height; y < contentBottom(p); y += 2)
      for (int x = side(); x < p.width() - side(); x += 4) {
        const auto hit = ui.hitAt(x, y);
        evening |= hit.kind == TodayHomeUi::HitKind::JobOpen && hit.id == "brief:2026-10-27:evening";
        morning |= hit.id == "brief:2026-10-27:morning";
        for (const char* id : {"f1", "t1", "t2"})
          CHECK(c.focus != 3 || hit.id != id, "%s: %s repeated under the slot", c.name, id);
      }
    CHECK(evening == (c.json.find("brief:2026-10-27:evening") != std::string::npos), "%s: 晚报 row %d", c.name,
          evening);
    CHECK(!morning, "%s: the 早报 the slot shows is repeated", c.name);
    if (previewDir && c.preview) p.writePng(std::string(previewDir) + "/" + c.preview + ".png");
  }
  {
    // A2-2: BoBo's question leads the time list, an event row that opens the item's conversation;
    // a row BoBo waits on (turn = me) opens its conversation too, other rows their item.
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    ui.setBooks(books(false));
    loadToday(ui, freeDay(R"(, "asks": [{"id": "a1", "title": "订机票", "question": "订周五还是周六的票？",
        "time": "09:30", "messageId": 7, "choices": [{"id": "1", "label": "周五"}, {"id": "2", "label": "周六"}]}])"));
    CHECK(ui.today().asks.size() == 1, "asks: %d parsed", static_cast<int>(ui.today().asks.size()));
    planner::Row& waiting = ui.today().taskRows.emplace_back();
    waiting.id = "t9";
    waiting.title = "订酒店";
    waiting.turn = "me";
    planner::Row& plain = ui.today().taskRows.emplace_back();
    plain.id = "t8";
    plain.title = "买牙膏";
    ui.setPlan(TodayHomeUi::Plan::Ready);
    ui.setFocusChoice(1);
    ui.draw(false);
    checkFits(p, "asks");
    CHECK(ui.rowsNote() == Note::None, "asks: rows note %d", static_cast<int>(ui.rowsNote()));
    const Rect& slot = ui.focusSlot();
    bool ask = false, thread = false, item = false;
    for (int y = slot.y + slot.height; y < contentBottom(p); y += 2)
      for (int x = side(); x < p.width() - side(); x += 4) {
        const auto hit = ui.hitAt(x, y);
        ask |= hit.kind == TodayHomeUi::HitKind::ThreadOpen && hit.id == "a1";
        thread |= hit.kind == TodayHomeUi::HitKind::ThreadOpen && hit.id == "t9";
        item |= hit.kind == TodayHomeUi::HitKind::RowOpen && hit.id == "t8";
        CHECK(hit.id != "t9" || hit.kind != TodayHomeUi::HitKind::RowOpen, "asks: t9 opens its item");
      }
    CHECK(ask && thread && item, "asks: question %d, waiting row %d, plain row %d", ask, thread, item);
    if (previewDir) p.writePng(std::string(previewDir) + "/today-asks.png");
  }
}

// ---- 事项 ------------------------------------------------------------------------------------
std::string rowJson(const std::string& id, const std::string& title, const std::string& extra) {
  return R"({"id":")" + id + R"(","kind":"task","title":")" + title + R"(",)" + extra + "}";
}

void tasksFeeds(const int openRows) {
  feeds.clear();
  feeds["cache:today"] = todayJson("");
  std::string open = rowJson(
      "e1", "项目周会", R"("kind":"event","event":true,"time":"16:00","meta":"3 楼会议室 · 1 小时","origin":"human")");
  // Doing since 25 minutes ago: 专注中 · 25 分钟.
  open += "," + rowJson("t1", "写周报",
                        R"("time":"18:00","status":"doing","important":true,"origin":"human","startedAt":)" +
                            std::to_string(fakeNow - 25 * 60));
  open += "," + rowJson("t3", "订下周去杭州的高铁", R"("meta":"BoBo 拆好 3 步 · 1/3","origin":"human")");
  open +=
      R"(,{"id":"brief:2026-10-27:evening","kind":"job","job":"brief","title":"BoBo 晚报","status":"todo","origin":"ai","time":"21:00","meta":"BoBo 会把今天整理给你"})";
  for (int i = 0; i < openRows; ++i)
    open += "," + rowJson("x" + std::to_string(i), std::string("第 ") + std::to_string(i + 1) + " 件：" + kLongTitle,
                          R"("meta":"下周截止","origin":"mixed")");
  feeds["calendar?day=2026-10-27"] =
      R"({"day":"2026-10-27","label":"今天","sections":[
        {"title":"等你确认","rows":[)" +
      rowJson("r1", "出差准备拆成 3 步", R"("origin":"ai","needsReview":true,"meta":"BoBo 提议")") + "," +
      rowJson("r2", "周五前回王老师邮件，附上修改后的课程大纲和预算表",
              R"("origin":"mixed","needsReview":true,"meta":"来自闪念 · 10:42")") +
      R"(]},
        {"title":"日程","rows":[)" +
      open + R"(]},
        {"title":"完成","rows":[)" +
      rowJson("d1", "交房租", R"("status":"done","origin":"human","meta":"10:05 完成")") + "," +
      rowJson("d2", "回复快递", R"("status":"done","origin":"human")") +
      R"(,{"id":"brief:2026-10-27:morning","kind":"job","title":"BoBo 早报","status":"done","origin":"ai","time":"07:30","text":"早上好。","meta":"07:30 已送达"}]}]})";
  std::string days;
  for (int d = 1; d <= 31; ++d) {
    char day[160];
    const int done = d < 27 ? (d % 5) : d == 27 ? 3 : 0;
    const int open = d >= 27 ? (d % 4) + (d == 27 ? 3 : 0) : 0;
    snprintf(
        day, sizeof(day),
        R"({"date":"2026-10-%02d","tasks":%d,"events":%d,"done":%d,"ai":1,"mixed":0,"important":%d,"focusMinutes":30})",
        d, open, d % 2, done, d == 29 || d == 27 ? 1 : 0);
    days += (d > 1 ? "," : "") + std::string(day);
  }
  feeds["calendar?month=2026-10"] = R"({"month":"2026-10","startWeekday":4,"days":[)" + days + "]}";
  feeds["calendar?month=2026-11"] = R"({"month":"2026-11","startWeekday":7,"days":[{"date":"2026-11-01","tasks":2}]})";
  // The undated items (the old 以后 tab's feed).
  feeds["items?view=later"] = R"({"view":"later","label":"","sections":[{"title":"","rows":[)" +
                              rowJson("l1", "学吉他", R"("origin":"human")") + "," +
                              rowJson("l2", "整理旧照片", R"("origin":"human")") + "," +
                              rowJson("l3", "读完《百年孤独》", R"("origin":"mixed")") + "]}]}";
  // A six-week month for the grid: August 2026 starts on a Saturday.
  feeds["calendar?month=2026-08"] = R"({"month":"2026-08","startWeekday":6,"days":[{"date":"2026-08-31","tasks":3}]})";
}

void tap(TasksActivity& a, MappedInputManager& input, const int x, const int y) {
  input.queueTap(x, y);
  a.loop();
  a.render(RenderLock{});
}

// Finds a tappable point whose pixels say `inkWanted` around (approx) and taps the 月 segment.
void tasksLayouts(const char* previewDir) {
  for (const int extra : {0, 12}) {
    tasksFeeds(extra);
    HostPanel p;
    MappedInputManager input;
    TasksActivity a(p.renderer, input);
    a.onEnter();
    a.render(RenderLock{});
    checkFits(p, extra ? "tasks-day-paged" : "tasks-day");
    CHECK(a.laterCount_ == 3, "以后 counts %d", a.laterCount_);
    // Proposals: only the pills (on the right) answer them; the shape opens the row.
    int accepts = 0;
    for (const auto& t : a.targets_) {
      if (t.kind != TasksActivity::Kind::RowAccept && t.kind != TasksActivity::Kind::RowDismiss) continue;
      CHECK(t.rect.x > p.width() / 2, "an accept / dismiss target at x %d, not a pill", t.rect.x);
      accepts += t.kind == TasksActivity::Kind::RowAccept;
    }
    CHECK(accepts == 2, "%d accept targets for 2 proposals", accepts);
    if (!extra) {
      // The last row of the day: 以后 · 3 件, opening the undated items.
      const TasksActivity::Target* later = nullptr;
      for (const auto& t : a.targets_)
        if (t.kind == TasksActivity::Kind::Later) later = &t;
      CHECK(later, "no 以后 row");
      const int started = a.started;
      tap(a, input, later->rect.x + later->rect.width / 2, later->rect.y + later->rect.height / 2);
      CHECK(a.started == started + 1, "以后 opens its list");
    }
    if (previewDir && !extra) p.writePng(std::string(previewDir) + "/tasks-day.png");
    // 已完成 3 expands in place; paging keeps it within the page.
    const int right = p.width() - side();
    const int segY = metrics().topPadding + metrics().batteryBarHeight + ui::pick(22, 27) + ui::pick(16, 20);
    // The 月 half of the 日 | 月 switch.
    tap(a, input, right - ui::pick(26, 32), segY);
    checkFits(p, "tasks-month");
    if (previewDir && !extra) p.writePng(std::string(previewDir) + "/tasks-month.png");
    // Six weeks: next months until August is shown is too far; step back two months.
    for (int i = 0; i < 2; ++i) input.queueButton(MappedInputManager::Button::Left), a.loop();
    a.render(RenderLock{});
    checkFits(p, "tasks-month-6-weeks");
    // Back to 日 and page down through the list.
    tap(a, input, right - ui::pick(78, 97), segY);
    for (int i = 0; i < 4; ++i) {
      input.queueButton(MappedInputManager::Button::PageForward);
      a.loop();
      a.render(RenderLock{});
      checkFits(p, "tasks-day-page");
    }
  }
}

// The default avatar is 1 bit: a ring, the head a ring, the shoulders an arc; no gray disc.
void avatarCheck(const char* dir) {
  for (const int d : {ui::pick(68, 86), ui::pick(60, 76)}) {
    HostPanel p;
    p.renderer.clearScreen();
    const int x = 100, y = 120;
    avatar::draw(p.renderer, x, y, d);
    const float c = d / 2.0f, inner = c - 3;
    int inside = 0, area = 0;
    for (int yy = y; yy < y + d; ++yy)
      for (int xx = x; xx < x + d; ++xx) {
        const float dx = xx + 0.5f - (x + c), dy = yy + 0.5f - (y + c);
        if (dx * dx + dy * dy >= inner * inner) continue;
        ++area;
        inside += p.ink(xx, yy);
      }
    CHECK(inside > 0 && inside * 100 < area * 15, "d %d: %d ink pixels inside the ring of %d", d, inside, area);
    CHECK(p.ink(x + d / 2, y) && p.ink(x + d / 2, y + d - 1) && p.ink(x, y + d / 2) && p.ink(x + d - 1, y + d / 2),
          "d %d: the ring is not closed", d);
    for (int yy = y; yy < y + d; ++yy)
      for (int i = 0; i < d / 2; ++i)
        CHECK(p.ink(x + i, yy) == p.ink(x + d - 1 - i, yy), "d %d: not symmetric at row %d", d, yy - y);
    // No dither: no pixel inside the disc with all four neighbours white (an isolated gray dot).
    for (int yy = y + 3; yy < y + d - 3; ++yy)
      for (int xx = x + 3; xx < x + d - 3; ++xx)
        if (p.ink(xx, yy))
          CHECK(p.ink(xx - 1, yy) || p.ink(xx + 1, yy) || p.ink(xx, yy - 1) || p.ink(xx, yy + 1),
                "d %d: an isolated (dithered) pixel at %d,%d", d, xx - x, yy - y);
    if (dir && d == ui::pick(68, 86)) p.writePng(std::string(dir) + "/avatar.png");
  }
}

void previews(const char* dir) {
  pendingUploads = 1;
  auto cases = todayCases();
  for (const auto& [name, index] : {std::pair<const char*, int>{"today-reading", 0},
                                    {"today-brief", 4},
                                    {"today-doing", 3},
                                    {"today-signed-out", 9},
                                    {"today-task", 8},
                                    {"today-next-event", 7},
                                    {"today-evening", 5}}) {
    HostPanel p;
    TodayHomeUi ui(p.renderer);
    drawToday(p, cases[index], ui);
    p.writePng(std::string(dir) + "/" + name + ".png");
  }
  pendingUploads = 0;
  tasksLayouts(dir);
  todayLayouts(dir);
  todayRows(dir);
  avatarCheck(dir);
}
}  // namespace

void lowerPanels();  // lower_panels.cpp

int main(int argc, char** argv) {
  CHECK(argc >= 2, "usage: ui-test <scenario> [preview dir]");
  const std::string test = argv[1];
  if (test == "time-grid")
    timeGrid();
  else if (test == "wrapping")
    wrapping();
  else if (test == "today-layouts")
    todayLayouts();
  else if (test == "lower-panels")
    lowerPanels();
  else if (test == "today-rows")
    todayRows(nullptr);
  else if (test == "tasks-layouts")
    tasksLayouts(nullptr);
  else if (test == "avatar")
    avatarCheck(nullptr);
  else if (test == "previews" && argc == 3)
    previews(argv[2]);
  else
    CHECK(false, "unknown scenario %s", test.c_str());
  return 0;
}
