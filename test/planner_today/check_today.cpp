// Today v2 logic layer, production sources (see run_tests.py). One scenario per run.
#include <ArduinoJson.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <string>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "network/BoBoCloud.h"
#include "planner/Agenda.h"
#include "planner/Calendar.h"
#include "planner/Planner.h"
#include "planner/TodayFocus.h"
#include "util/TimeUtils.h"

// ---- environment ---------------------------------------------------------------------------
int bobocloud::plannerRequest(const char*, const std::string&, const std::string&, JsonDocument&,
                              const std::atomic<bool>*) {
  return -1;  // the planner worker never runs in these scenarios
}

// PersistableStore's SD layer: an in-memory card, so saveToFile/loadFromFile run for real.
std::map<std::string, std::string> files;
bool PersistableStoreBase::writeDocToFile(const char* path, const JsonDocument& doc) {
  std::string out;
  serializeJson(doc, out);
  files[path] = out;
  return true;
}
bool PersistableStoreBase::readDocFromFile(const char* path, JsonDocument& doc) {
  const auto it = files.find(path);
  return it != files.end() && !deserializeJson(doc, it->second);
}

// The trusted clock (0 = untrusted); local time is UTC here.
uint32_t fakeNow = 0;
uint32_t TimeUtils::getCurrentValidTimestamp() { return fakeNow; }
bool TimeUtils::getLocalDateTime(const uint32_t epochSeconds, std::tm& out) {
  const time_t t = static_cast<time_t>(epochSeconds);
  return gmtime_r(&t, &out) != nullptr;
}

using todayfocus::Mode;
using todayfocus::Signals;

constexpr uint32_t kTs = 1793030000;
// 2026-10-27 08:12 UTC.
constexpr uint32_t kMorning = 1793059200u + 8 * 3600 + 12 * 60;

constexpr const char* kLegacy = R"({
  "day": "2026-10-27", "label": "10月27日 周二", "greeting": "早上好", "clock": "08:12", "ts": 1793030000,
  "counts": {"tasks": 3, "events": 1, "done": 1, "inbox": 2},
  "focus": {"id": "f1", "kind": "task", "title": "写周报", "star": 2, "when": "今天 18:00", "status": "todo",
            "steps": [1, 3]},
  "events": [{"id": "e1", "kind": "event", "title": "项目会", "time": "14:00", "status": "todo"}],
  "tasks": [{"id": "t1", "kind": "task", "title": "回复邮件", "status": "todo"}],
  "cards": [], "upcoming": [{"day": "明天", "title": "报名雅思考试", "more": 1}],
  "diary": null,
  "heat": {"startHour": 4, "now": 5, "levels": [0,1,2,0,0,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]}
})";

constexpr const char* kV2 = R"({
  "day": "2026-10-27", "label": "10月27日 周二", "ts": 1793030000,
  "counts": {"tasks": 4, "events": 1, "done": 3, "inbox": 0},
  "focus": {"id": "f1", "kind": "task", "title": "写周报", "status": "doing", "startedAt": 1793028500,
            "origin": "ai"},
  "tasks": [{"id": "t1", "title": "a", "origin": "mixed", "needsReview": true, "star": 4},
            {"id": "t2", "title": "b", "origin": "robot", "important": true},
            {"id": "t3", "title": "c", "origin": "human", "star": 3, "needsReview": "yes"}],
  "brief": {"kind": "evening", "text": "今天做完了 3 件事。明天先写周报。", "day": "2026-10-27",
            "generatedAt": "2026-10-27T10:05:00Z",
            "items": [{"id": "a", "title": "写周报"}, {"id": "b", "title": ""}, {"id": "c", "title": "回复邮件"},
                      {"title": "没有编号"}, {"id": "d", "title": "第四件"}]},
  "nextEvent": {"id": "e1", "title": "项目会", "time": "14:00", "minutes": 25, "where": "3楼会议室"},
  "capsules": {"today": 2},
  "focusStats": {"minutes": 95, "done": 3},
  "heat": {"startHour": 4, "slotMinutes": 15, "now": 37, "levels": []}
})";

uint8_t slotLevel(const int i) { return i % 7 == 0 ? 2 : i % 3 == 0 ? 1 : 0; }

bool parse(JsonDocument& doc, const char* json, planner::Today& out) {
  assert(!deserializeJson(doc, json));
  return planner::parseToday(doc.as<JsonVariantConst>(), out);
}

planner::Today parsed(const char* json) {
  JsonDocument doc;
  planner::Today today;
  assert(parse(doc, json, today));
  return today;
}

// Heat of a minimal snapshot with `heat` spliced in.
planner::Heat heatOf(const char* heat) {
  const std::string json = std::string(R"({"day":"2026-10-27","heat":)") + heat + "}";
  return parsed(json.c_str()).heat;
}

// ---- parsing -----------------------------------------------------------------------------------
void parseLegacy() {
  const planner::Today t = parsed(kLegacy);
  assert(t.valid && t.ts == kTs && t.day == "2026-10-27" && t.tasks == 3 && t.inbox == 2);
  assert(t.hasFocus && t.focus.title == "写周报" && t.focus.startedAt == 0 && t.focus.origin == planner::Origin::Human);
  assert(t.eventRows.size() == 1 && t.eventRows[0].event && t.eventRows[0].origin == planner::Origin::Human);
  // The original 24 hour cells: hourly view and raw slots coincide.
  const planner::Heat& h = t.heat;
  assert(h.valid && h.slotMinutes == 60 && h.slotCount == 24 && h.nowSlot == 5 && h.now == 5 && h.startHour == 4);
  for (int i = 0; i < 24; ++i) assert(h.levels[i] == h.slots[i]);
  assert(h.levels[1] == 1 && h.levels[2] == 2 && h.levels[5] == 1 && h.levels[23] == 0);
  // Fields the old cloud never sends stay at their documented defaults.
  assert(!t.brief.valid && t.brief.items.empty() && !t.nextEvent.valid && t.nextEvent.minutes == -1);
  assert(!t.focusStats.valid && t.focusStats.minutes == 0 && t.capsulesToday == -1);
  assert(!t.focus.important && !t.focus.needsReview && !t.eventRows[0].needsReview);
  // An old heat without startHour (and without now, which used to default to 0) still draws.
  const planner::Heat old = heatOf(R"({"levels":[1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0]})");
  assert(old.valid && old.startHour == 0 && old.now == 0 && old.levels[0] == 1);
}

void parseV2() {
  JsonDocument doc;
  assert(!deserializeJson(doc, kV2));
  JsonArray levels = doc["heat"]["levels"].to<JsonArray>();
  for (int i = 0; i < planner::kHeatMaxSlots; ++i) levels.add(slotLevel(i));
  planner::Today t;
  assert(planner::parseToday(doc.as<JsonVariantConst>(), t) && t.valid);

  assert(t.focus.status == "doing" && t.focus.startedAt == 1793028500u && t.focus.origin == planner::Origin::Ai);
  assert(t.taskRows.size() == 3);
  assert(t.taskRows[0].origin == planner::Origin::Mixed);
  assert(t.taskRows[1].origin == planner::Origin::Human);  // unknown values read as the user's own
  assert(t.taskRows[2].origin == planner::Origin::Human);
  // The lamp: star >= 4 or the explicit flag. needsReview only from a JSON true.
  assert(t.taskRows[0].important && t.taskRows[0].needsReview);
  assert(t.taskRows[1].important && !t.taskRows[1].needsReview);
  assert(!t.taskRows[2].important && !t.taskRows[2].needsReview);
  assert(!t.focus.important && !t.focus.needsReview);

  const planner::Brief& b = t.brief;
  assert(b.valid && b.kind == planner::Brief::Kind::Evening && b.day == "2026-10-27");
  assert(b.text == "今天做完了 3 件事。明天先写周报。" && b.generatedAt == "2026-10-27T10:05:00Z");
  // Untitled items are skipped; at most kBriefItems are kept, in order.
  assert(b.items.size() == planner::kBriefItems);
  assert(b.items[0].id == "a" && b.items[0].title == "写周报");
  assert(b.items[1].id == "c" && b.items[1].title == "回复邮件");
  assert(b.items[2].id.empty() && b.items[2].title == "没有编号");

  const planner::NextEvent& e = t.nextEvent;
  assert(e.valid && e.id == "e1" && e.title == "项目会" && e.time == "14:00" && e.where == "3楼会议室" &&
         e.minutes == 25);
  assert(t.capsulesToday == 2);
  assert(t.focusStats.valid && t.focusStats.minutes == 95 && t.focusStats.done == 3);

  // 96 quarter-hour slots: kept as sent, and folded into 24 hourly cells (max per hour).
  const planner::Heat& h = t.heat;
  assert(h.valid && h.slotMinutes == 15 && h.slotCount == 96 && h.nowSlot == 37 && h.now == 9 && h.startHour == 4);
  for (int i = 0; i < 96; ++i) assert(h.slots[i] == slotLevel(i));
  for (int hour = 0; hour < 24; ++hour) {
    uint8_t expected = 0;
    for (int q = 0; q < 4; ++q) expected = std::max(expected, slotLevel(hour * 4 + q));
    assert(h.levels[hour] == expected);
  }
}

void parseHeat() {
  auto levels = [](const int count, const char* value = "1") {
    std::string out = "[";
    for (int i = 0; i < count; ++i) out += (i ? "," : "") + std::string(value);
    return out + "]";
  };
  auto heat = [&](const int slotMinutes, const int count, const int now) {
    const std::string json = "{\"slotMinutes\":" + std::to_string(slotMinutes) + ",\"now\":" + std::to_string(now) +
                             ",\"levels\":" + levels(count) + "}";
    return heatOf(json.c_str());
  };
  // Half hours: 48 slots, the last one is hour 23.
  const planner::Heat half = heat(30, 48, 47);
  assert(half.valid && half.slotCount == 48 && half.now == 23 && half.levels[23] == 1);
  // A partial day is fine; hours past the last slot stay empty.
  const planner::Heat part = heat(60, 6, 5);
  assert(part.valid && part.slotCount == 6 && part.levels[5] == 1 && part.levels[6] == 0);
  // Slot lengths that do not divide the hour, an overlong day, too many slots, a bad now.
  for (const int minutes : {7, 0, -15, 45, 120}) assert(!heat(minutes, 24, 0).valid);
  assert(!heat(60, 25, 0).valid);  // 25 hours
  assert(!heat(15, 97, 0).valid);  // more than kHeatMaxSlots
  assert(heat(5, 96, 0).valid);    // 96 five-minute slots: 8 hours, allowed
  assert(!heat(60, 24, 24).valid && !heat(60, 24, -1).valid && !heat(15, 0, 0).valid);
  // Levels clamp into 0..2; anything that is not a number reads as 0.
  const planner::Heat clamp = heatOf(R"({"now":2,"levels":[5,-3,"x",2,1]})");
  assert(clamp.valid && clamp.slots[0] == 2 && clamp.slots[1] == 0 && clamp.slots[2] == 0 && clamp.slots[3] == 2);
  // startHour outside the day falls back to midnight; the heat stays valid.
  assert(heatOf(R"({"startHour":24,"now":0,"levels":[1]})").startHour == 0);
  assert(heatOf(R"({"startHour":"4","now":0,"levels":[1]})").startHour == 0);
  assert(heatOf(R"({"startHour":-2,"now":0,"levels":[1]})").startHour == 0);
  assert(heatOf(R"({"startHour":23,"now":0,"levels":[1]})").startHour == 23);
  // Not an object.
  assert(!heatOf("null").valid && !heatOf("[0,1]").valid && !heatOf("3").valid);
  // A re-parse starts from scratch: no heat left over from the previous snapshot.
  JsonDocument doc;
  planner::Today t;
  assert(parse(doc, kLegacy, t) && t.heat.valid && t.capsulesToday == -1);
  assert(parse(doc, R"({"day":"2026-10-28","capsules":{"today":4}})", t) && !t.heat.valid && t.capsulesToday == 4);
  assert(parse(doc, R"({"day":"2026-10-28"})", t) && t.capsulesToday == -1 && !t.hasFocus);
}

void parseOptional() {
  // brief
  for (const char* brief : {"null", "[]", "{}", R"({"kind":"morning"})", R"({"text":"","items":[{"title":""}]})"})
    assert(!parsed((std::string(R"({"day":"d","brief":)") + brief + "}").c_str()).brief.valid);
  planner::Today t = parsed(R"({"day":"d","brief":{"items":[{"id":"x","title":"只有事项"}]}})");
  assert(t.brief.valid && t.brief.text.empty() && t.brief.kind == planner::Brief::Kind::Day &&
         t.brief.items.size() == 1);
  assert(parsed(R"({"day":"d","brief":{"kind":"morning","text":"早"}})").brief.kind == planner::Brief::Kind::Morning);
  assert(parsed(R"({"day":"d","brief":{"kind":"noon","text":"午"}})").brief.kind == planner::Brief::Kind::Day);
  t = parsed(R"({"day":"d","brief":{"text":"t","items":[{"title":"1"},{"title":"2"},{"title":"3"},{"title":"4"},
             {"title":"5"},{"title":"6"},{"title":"7"},{"title":"8"},{"title":"9"},{"title":"10"}]}})");
  assert(t.brief.items.size() == planner::kBriefItems && t.brief.items.capacity() == planner::kBriefItems);
  assert(parsed(R"({"day":"d","brief":{"text":"t","items":"x"}})").brief.items.empty());
  // nextEvent
  t = parsed(R"({"day":"d","nextEvent":{"title":"会"}})");
  assert(t.nextEvent.valid && t.nextEvent.minutes == -1 && t.nextEvent.id.empty());
  assert(parsed(R"({"day":"d","nextEvent":{"title":"会","minutes":-5}})").nextEvent.minutes == -1);
  assert(parsed(R"({"day":"d","nextEvent":{"title":"会","minutes":"5"}})").nextEvent.minutes == -1);
  assert(parsed(R"({"day":"d","nextEvent":{"title":"会","minutes":0}})").nextEvent.minutes == 0);
  assert(!parsed(R"({"day":"d","nextEvent":{"minutes":5}})").nextEvent.valid);
  assert(!parsed(R"({"day":"d","nextEvent":null})").nextEvent.valid);
  // focusStats
  t = parsed(R"({"day":"d","focusStats":{"minutes":-4,"done":-1}})");
  assert(t.focusStats.valid && t.focusStats.minutes == 0 && t.focusStats.done == 0);
  assert(parsed(R"({"day":"d","focusStats":{}})").focusStats.valid);
  assert(!parsed(R"({"day":"d","focusStats":null})").focusStats.valid);
  // capsules
  assert(parsed(R"({"day":"d","capsules":{"today":"2"}})").capsulesToday == -1);
  assert(parsed(R"({"day":"d","capsules":{"today":-3}})").capsulesToday == 0);
  assert(parsed(R"({"day":"d","capsules":{"today":0}})").capsulesToday == 0);
  assert(parsed(R"({"day":"d","capsules":5})").capsulesToday == -1);
  // focus.startedAt
  assert(parsed(R"({"day":"d","focus":{"title":"x","startedAt":-1}})").focus.startedAt == 0);
  assert(parsed(R"({"day":"d","focus":{"title":"x","startedAt":"1793028500"}})").focus.startedAt == 0);
  // Without a day the snapshot is rejected, as before.
  JsonDocument doc;
  planner::Today none;
  assert(!parse(doc, R"({"label":"x","brief":{"text":"t"}})", none) && !none.valid);
}

// ---- focus slot --------------------------------------------------------------------------------
Signals everything() {
  Signals s;
  s.signedIn = true;
  s.hasBook = true;
  s.hasFocus = true;
  s.focusDoing = true;
  s.nextEventMinutes = 10;
  s.readRecently = true;
  s.localHour = 8;
  s.hasBrief = true;
  return s;
}

Mode autoMode(const Signals& s) { return todayfocus::resolve(CrossPointSettings::TODAY_FOCUS_AUTO, s); }

void focusOrder() {
  static_assert(CrossPointSettings::TODAY_FOCUS_AUTO == 0 && CrossPointSettings::TODAY_FOCUS_READING == 1 &&
                CrossPointSettings::TODAY_FOCUS_TASK == 2 && CrossPointSettings::TODAY_FOCUS_BRIEF == 3 &&
                CrossPointSettings::TODAY_FOCUS_COUNT == 4);
  // Peel the signals off in the documented order; each step exposes the next rule.
  Signals s = everything();
  assert(autoMode(s) == Mode::Task);  // 1. the focus row is in progress
  s.focusDoing = false;
  assert(autoMode(s) == Mode::NextEvent);  // 2. an event within 30 minutes
  for (const int minutes : {0, 29, 30}) {
    s.nextEventMinutes = minutes;
    assert(autoMode(s) == Mode::NextEvent);
  }
  s.nextEventMinutes = 31;
  assert(autoMode(s) == Mode::Reading);  // 3. read within the hour
  s.nextEventMinutes = -1;
  assert(autoMode(s) == Mode::Reading);
  s.readRecently = false;
  assert(autoMode(s) == Mode::Brief);  // 4. morning with a brief
  s.localHour = 0;
  assert(autoMode(s) == Mode::Brief);
  s.localHour = 10;
  assert(autoMode(s) == Mode::Brief);
  s.localHour = 11;
  assert(autoMode(s) == Mode::Task);  // 5. a task to do first
  s.localHour = -1;                   // clock unknown: no morning rule
  assert(autoMode(s) == Mode::Task);
  s.localHour = 8;
  s.hasBrief = false;
  assert(autoMode(s) == Mode::Task);
  s.hasFocus = false;
  assert(autoMode(s) == Mode::Reading);  // 6. the book...
  s.hasBook = false;
  assert(autoMode(s) == Mode::Brief);  // ...else BoBo 今日 (its empty state)

  // A recent read without a book to show falls through.
  s = everything();
  s.focusDoing = false;
  s.nextEventMinutes = -1;
  s.hasBook = false;
  assert(autoMode(s) == Mode::Brief);
  // "doing" without a focus row is not rule 1.
  s = Signals{};
  s.signedIn = true;
  s.focusDoing = true;
  assert(autoMode(s) == Mode::Brief);

  // Manual choices win over every signal and never pick 下一个日程.
  using Settings = CrossPointSettings;
  assert(todayfocus::resolve(Settings::TODAY_FOCUS_READING, everything()) == Mode::Reading);
  assert(todayfocus::resolve(Settings::TODAY_FOCUS_TASK, everything()) == Mode::Task);
  assert(todayfocus::resolve(Settings::TODAY_FOCUS_BRIEF, everything()) == Mode::Brief);
  s = Signals{};
  s.signedIn = true;
  assert(todayfocus::resolve(Settings::TODAY_FOCUS_TASK, s) == Mode::Task);  // its empty state
  assert(todayfocus::resolve(Settings::TODAY_FOCUS_READING, s) == Mode::Reading);
  // Out-of-range stored values behave as 自动.
  for (const uint8_t choice : {uint8_t{4}, uint8_t{9}, uint8_t{255}}) {
    s = everything();
    assert(todayfocus::resolve(choice, s) == Mode::Task);
    s.focusDoing = false;
    assert(todayfocus::resolve(choice, s) == Mode::NextEvent);
  }

  // Signed out: the book whenever there is one, whatever was chosen.
  s = everything();
  s.signedIn = false;
  for (const uint8_t choice : {0, 1, 2, 3}) assert(todayfocus::resolve(choice, s) == Mode::Reading);
  s = Signals{};
  assert(autoMode(s) == Mode::Brief);
  assert(todayfocus::resolve(Settings::TODAY_FOCUS_TASK, s) == Mode::Task);
}

void focusSignals() {
  using todayfocus::minutesLeft;
  // The reported wait shrinks with the time since the snapshot; past events drop out.
  assert(minutesLeft(25, kTs, kTs + 5 * 60) == 20);
  assert(minutesLeft(25, kTs, kTs + 25 * 60) == 0);
  assert(minutesLeft(25, kTs, kTs + 25 * 60 + 59) == 0);
  assert(minutesLeft(25, kTs, kTs + 26 * 60) == -1);
  assert(minutesLeft(25, 0, kTs) == 25 && minutesLeft(25, kTs, 0) == 25 && minutesLeft(25, kTs, kTs - 100) == 25);
  assert(minutesLeft(-1, kTs, kTs) == -1);
  using todayfocus::readWithin;
  assert(!readWithin(0, kTs) && readWithin(kTs, kTs) && readWithin(kTs - 3600, kTs));
  assert(!readWithin(kTs - 3601, kTs) && !readWithin(kTs + 5, kTs));

  // No snapshot (signed out, nothing cached): only the device's own signals.
  const planner::Today empty;
  Signals s = todayfocus::signalsFor(empty, false, true, false, kTs, 30);
  assert(!s.hasFocus && s.nextEventMinutes == -1 && !s.hasBrief && s.localHour == -1 && s.hasBook);
  assert(autoMode(s) == Mode::Reading);
  assert(autoMode(todayfocus::signalsFor(empty, true, false, false, kTs, 8)) == Mode::Brief);

  // The old snapshot: a focus row to do, no new fields.
  const planner::Today legacy = parsed(kLegacy);
  s = todayfocus::signalsFor(legacy, true, true, false, kMorning, 8);
  assert(s.hasFocus && !s.focusDoing && s.nextEventMinutes == -1 && !s.hasBrief && s.localHour == 8);
  assert(autoMode(s) == Mode::Task);
  assert(autoMode(todayfocus::signalsFor(legacy, true, true, true, kMorning, 8)) == Mode::Reading);

  // The new snapshot: in progress beats everything.
  planner::Today v2 = parsed(kV2);
  assert(autoMode(todayfocus::signalsFor(v2, true, true, true, kTs, 8)) == Mode::Task);
  v2.focus.status = "todo";
  assert(autoMode(todayfocus::signalsFor(v2, true, true, true, kTs + 10 * 60, 8)) == Mode::NextEvent);
  assert(todayfocus::signalsFor(v2, true, true, true, kTs + 10 * 60, 8).nextEventMinutes == 15);
  assert(autoMode(todayfocus::signalsFor(v2, true, true, true, 0, 8)) == Mode::NextEvent);  // clock unknown
  // The event started: next rule (read recently).
  assert(autoMode(todayfocus::signalsFor(v2, true, true, true, kTs + 26 * 60, 8)) == Mode::Reading);
  assert(autoMode(todayfocus::signalsFor(v2, true, true, false, kTs + 26 * 60, 8)) == Mode::Brief);
  assert(autoMode(todayfocus::signalsFor(v2, true, true, false, kTs + 26 * 60, 14)) == Mode::Task);
  // A brief written for another day does not count; one without a day does.
  v2.brief.day = "2026-10-26";
  assert(!todayfocus::signalsFor(v2, true, true, false, kTs, 8).hasBrief);
  v2.brief.day.clear();
  assert(todayfocus::signalsFor(v2, true, true, false, kTs, 8).hasBrief);
  v2.brief = {};
  assert(autoMode(todayfocus::signalsFor(v2, true, true, false, kTs + 26 * 60, 8)) == Mode::Task);
}

void focusClock() {
  // Trusted clock: the reader's close time is kept in APP_STATE.
  fakeNow = kMorning;
  ticks = 1000;
  todayfocus::noteReadingEnded();
  assert(APP_STATE.lastReadAt == kMorning && todayfocus::readRecently());
  fakeNow = kMorning + 3600;
  assert(todayfocus::readRecently());
  fakeNow = kMorning + 3601;
  assert(!todayfocus::readRecently());
  // Untrusted clock at close: lastReadAt is cleared and this boot's monotonic stamp answers.
  fakeNow = 0;
  todayfocus::noteReadingEnded();
  assert(APP_STATE.lastReadAt == 0 && todayfocus::readRecently());
  ticks += 3600 * 1000;
  assert(todayfocus::readRecently());
  ticks += 1;
  assert(!todayfocus::readRecently());
  // The clock became trusted after the close: still the monotonic stamp.
  todayfocus::noteReadingEnded();
  fakeNow = kMorning;
  assert(todayfocus::readRecently());
  // A trusted lastReadAt answers before this boot's stamp: two hours ago is not recent.
  APP_STATE.lastReadAt = kMorning - 7200;
  assert(!todayfocus::readRecently());

  // Local hour, -1 while the clock is not trusted.
  fakeNow = 0;
  assert(todayfocus::localHour() == -1);
  fakeNow = kMorning;
  assert(todayfocus::localHour() == 8);
  fakeNow = kMorning + 3 * 3600;
  assert(todayfocus::localHour() == 11);
}

// ---- persistence ------------------------------------------------------------------------------
std::string settingsFile() { return files[CrossPointSettings::getFilePath()]; }

void settings() {
  auto& s = SETTINGS;
  assert(s.todayFocus == CrossPointSettings::TODAY_FOCUS_READING);  // default 正在读 (2.5.5)
  for (const uint8_t choice : {CrossPointSettings::TODAY_FOCUS_READING, CrossPointSettings::TODAY_FOCUS_TASK,
                               CrossPointSettings::TODAY_FOCUS_BRIEF, CrossPointSettings::TODAY_FOCUS_AUTO}) {
    s.todayFocus = choice;
    assert(s.saveToFile());
    assert(settingsFile().find("\"todayFocus\":" + std::to_string(choice)) != std::string::npos);
    s.todayFocus = 77;
    assert(s.loadFromFile() && s.todayFocus == choice);
  }
  // Missing (a file from before this setting), out of range or not a number: the default 正在读.
  auto loadWith = [&](const char* value) {
    JsonDocument doc;
    assert(!deserializeJson(doc, settingsFile()));
    if (value)
      doc["todayFocus"] = serialized(value);
    else
      doc.remove("todayFocus");
    std::string text;
    serializeJson(doc, text);
    files[CrossPointSettings::getFilePath()] = text;
    s.todayFocus = CrossPointSettings::TODAY_FOCUS_BRIEF;
    assert(s.loadFromFile());
    return s.todayFocus;
  };
  assert(loadWith(nullptr) == CrossPointSettings::TODAY_FOCUS_READING);
  for (const char* bad : {"4", "7", "255", "-1", "\"2\"", "2.5", "null"})
    assert(loadWith(bad) == CrossPointSettings::TODAY_FOCUS_READING);
  // A saved 自动 (the former default) is a choice and stays.
  assert(loadWith("0") == CrossPointSettings::TODAY_FOCUS_AUTO);
  assert(loadWith("2") == CrossPointSettings::TODAY_FOCUS_TASK);
}

void state() {
  auto& state = APP_STATE;
  assert(state.lastReadAt == 0);
  state.lastReadAt = kMorning;
  assert(state.saveToFile());
  const std::string path = CrossPointState::getFilePath();
  assert(files[path].find("\"lastReadAt\":" + std::to_string(kMorning)) != std::string::npos);
  state.lastReadAt = 0;
  assert(state.loadFromFile() && state.lastReadAt == kMorning);
  // Older state files have no lastReadAt; a negative value is not a time.
  for (const char* value : {static_cast<const char*>(nullptr), "-5", "\"x\""}) {
    JsonDocument doc;
    assert(!deserializeJson(doc, files[path]));
    if (value)
      doc["lastReadAt"] = serialized(value);
    else
      doc.remove("lastReadAt");
    files[path].clear();
    serializeJson(doc, files[path]);
    state.lastReadAt = 1;
    assert(state.loadFromFile() && state.lastReadAt == 0);
  }
}

// ---- Braun v2: rows, agenda, calendar ----------------------------------------------------------
planner::Row rowOf(const char* json) {
  JsonDocument doc;
  assert(!deserializeJson(doc, json));
  planner::Row row;
  planner::parseRow(doc.as<JsonVariantConst>(), row);
  return row;
}

void rowFields() {
  // meta and the job rows of the day view.
  planner::Row r =
      rowOf(R"({"id":"a","kind":"task","title":"写周报","meta":"今天 18:00 截止 · 1/3 步","time":"18:00"})");
  assert(r.meta == "今天 18:00 截止 · 1/3 步" && r.time == "18:00" && !r.job && !r.event && r.text.empty());
  r = rowOf(R"({"id":"brief:2026-10-27:morning","kind":"job","job":"brief","title":"BoBo 早报","status":"done",
              "origin":"ai","time":"07:30","text":"早上好。","meta":"07:30 已送达"})");
  assert(r.job && !r.event && r.done() && r.origin == planner::Origin::Ai && r.text == "早上好。");
  // `text` belongs to jobs only; `event: true` without the kind still is an event.
  assert(rowOf(R"({"id":"t","kind":"task","title":"x","text":"not a brief"})").text.empty());
  assert(rowOf(R"({"id":"e","title":"会","event":true})").event);
  // A 409 refusal shows the cloud's line, like a 400.
  planner::Job job;
  job.status = 409;
  job.doc["message"] = "这件事已经不用了。";
  assert(job.errorText() == "这件事已经不用了。");
}

void glyphKind() {
  using planner::Glyph;
  using planner::GlyphState;
  assert(planner::glyphOf(rowOf(R"({"title":"a"})")) == Glyph::Human);  // no origin: the user's
  assert(planner::glyphOf(rowOf(R"({"title":"a","origin":"human"})")) == Glyph::Human);
  assert(planner::glyphOf(rowOf(R"({"title":"a","origin":"ai"})")) == Glyph::Ai);
  assert(planner::glyphOf(rowOf(R"({"title":"a","origin":"mixed"})")) == Glyph::Mixed);
  assert(planner::glyphOf(rowOf(R"({"title":"a","origin":"robot"})")) == Glyph::Human);
  // Events are bars whoever wrote them; a proposal waiting for a yes is ◇ whatever its origin.
  assert(planner::glyphOf(rowOf(R"({"title":"a","kind":"event","origin":"ai"})")) == Glyph::Event);
  assert(planner::glyphOf(rowOf(R"({"title":"a","origin":"ai","needsReview":true})")) == Glyph::Mixed);
  assert(planner::glyphOf(rowOf(R"({"title":"a","kind":"event","needsReview":true})")) == Glyph::Mixed);
  assert(planner::glyphOf(rowOf(R"({"title":"a","kind":"job","origin":"human"})")) == Glyph::Ai);
  // State is the fill.
  assert(planner::stateOf(rowOf(R"({"title":"a","status":"todo"})")) == GlyphState::Todo);
  assert(planner::stateOf(rowOf(R"({"title":"a"})")) == GlyphState::Todo);
  assert(planner::stateOf(rowOf(R"({"title":"a","status":"doing"})")) == GlyphState::Doing);
  assert(planner::stateOf(rowOf(R"({"title":"a","status":"done"})")) == GlyphState::Done);
  // Clock times.
  assert(planner::clockMinutes("00:00") == 0 && planner::clockMinutes("18:05") == 18 * 60 + 5);
  assert(planner::clockMinutes("9:30") == 9 * 60 + 30 && planner::clockMinutes("23:59") == 23 * 60 + 59);
  for (const char* bad : {"", "全天", "24:00", "12:60", "1230", "12:3", "a1:00", ":30", "123:00", "12:300"})
    assert(planner::clockMinutes(bad) == -1);
}

void agendaOrder() {
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({
    "day": "2026-10-27", "counts": {"tasks": 5, "events": 2, "done": 3},
    "focus": {"id": "f", "title": "先做的", "status": "todo"},
    "cards": [{"id": "c1", "title": "提醒", "options": [{"key": "done", "label": "做完了"}, {"key": "later1h", "label": "1 小时后"}]}],
    "events": [{"id": "e2", "kind": "event", "title": "晚饭", "time": "19:00"},
               {"id": "e1", "kind": "event", "title": "周会", "time": "16:00"},
               {"id": "e3", "kind": "event", "title": "全天会", "time": "全天"}],
    "tasks": [{"id": "t1", "title": "无时间 A"},
              {"id": "f", "title": "先做的"},
              {"id": "t2", "title": "写周报", "time": "18:00"},
              {"id": "r1", "title": "拆成 3 步？", "origin": "ai", "needsReview": true},
              {"id": "t3", "title": "无时间 B"},
              {"id": "r2", "title": "回邮件？", "origin": "mixed", "needsReview": true, "time": "09:00"}]
  })"));
  planner::Today t;
  assert(planner::parseToday(doc.as<JsonVariantConst>(), t));
  assert(planner::todayLeft(t) == 7 && planner::todayTotal(t) == 10);
  auto ids = [](const std::vector<planner::AgendaEntry>& entries) {
    std::string out;
    for (const auto& e : entries) out += (out.empty() ? "" : ",") + (e.card ? "card:" + e.card->id : e.row->id);
    return out;
  };
  // Cards first, then proposals (cloud order), then by time, then untimed in cloud order
  // (events before tasks); the focus row is left out.
  assert(ids(planner::todayAgenda(t, {"f"}, 20)) == "card:c1,r1,r2,e1,t2,e2,e3,t1,t3");
  // Limits cut from the end; brief items shown in the slot are left out too.
  assert(ids(planner::todayAgenda(t, {"f"}, 3)) == "card:c1,r1,r2");
  assert(ids(planner::todayAgenda(t, {"f", "r1", "e1"}, 4)) == "card:c1,r2,t2,e2");
  assert(ids(planner::todayAgenda(t, {}, 20)).find(",f,") != std::string::npos);
  assert(planner::todayAgenda(t, {}, 0).empty());
  t.cards.clear();
  assert(ids(planner::todayAgenda(t, {"f"}, 3)) == "r1,r2,e1");
  // Ids may be empty (old rows): they are never "shown" by an empty focus id.
  planner::Today blank;
  assert(planner::todayAgenda(blank, {}, 3).empty() && planner::todayLeft(blank) == 0);
}

void dates() {
  using planner::Date;
  Date d;
  assert(planner::parseDate("2026-10-27", d) && d.year == 2026 && d.month == 10 && d.day == 27);
  assert(planner::weekday(d) == 2);  // a Tuesday
  assert(planner::weekday(Date{1970, 1, 1}) == 4 && planner::weekday(Date{2026, 11, 1}) == 7);
  assert(planner::weekday(Date{2024, 2, 29}) == 4 && planner::weekday(Date{2000, 1, 3}) == 1);
  assert(planner::weekStart(d) == (Date{2026, 10, 26}) &&
         planner::weekStart(Date{2026, 11, 1}) == (Date{2026, 10, 26}));
  assert(planner::addDays(d, 5) == (Date{2026, 11, 1}) &&
         planner::addDays(Date{2025, 1, 1}, -1) == (Date{2024, 12, 31}));
  assert(planner::addDays(Date{2024, 2, 28}, 1) == (Date{2024, 2, 29}) &&
         planner::addDays(Date{2023, 2, 28}, 1) == (Date{2023, 3, 1}));
  assert(planner::addMonths(d, 3) == (Date{2027, 1, 1}) && planner::addMonths(d, -10) == (Date{2025, 12, 1}));
  assert(planner::daysInMonth(2024, 2) == 29 && planner::daysInMonth(2100, 2) == 28 &&
         planner::daysInMonth(2000, 2) == 29);
  assert(planner::formatDate(Date{2026, 3, 7}) == "2026-03-07" && planner::formatMonth(2026, 3) == "2026-03");
  for (const char* bad : {"", "2026-1-27", "2026-13-01", "2026-02-30", "2026-10-27T", "abcd-ef-gh", "1969-12-31"})
    assert(!planner::parseDate(bad, d));
  assert(planner::compare(Date{2026, 10, 27}, Date{2026, 11, 1}) < 0 && planner::compare(d, d) == 0);
  assert(planner::parseIsoUtc("2026-10-27T07:30:00.000Z") == 1793059200u + 7 * 3600 + 30 * 60);
  assert(planner::parseIsoUtc("2026-10-27T07:30:05Z") == 1793059200u + 7 * 3600 + 30 * 60 + 5);
  assert(planner::parseIsoUtc("2026-10-27T07:30Z") == 1793059200u + 7 * 3600 + 30 * 60);
  for (const char* bad : {"", "2026-10-27", "2026-10-27T07:30:00+08:00", "2026-10-27 07:30:00Z", "2026-10-27T25:00Z"})
    assert(planner::parseIsoUtc(bad) == 0);
}

void calendarMonth() {
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({"month": "2026-10", "startWeekday": 4, "days": [
    {"date": "2026-10-01", "tasks": 1, "events": 0, "done": 2, "ai": 1, "mixed": 0, "important": 0, "focusMinutes": 30},
    {"date": "2026-10-27", "tasks": 4, "events": 2, "done": 3, "ai": 2, "mixed": 2, "important": 1, "focusMinutes": 185},
    {"date": "2026-11-01", "tasks": 9},
    {"date": "bad", "tasks": 9},
    {"date": "2026-10-31", "tasks": -3, "events": 70000}
  ]})"));
  planner::CalendarMonth m;
  assert(planner::parseCalendarMonth(doc.as<JsonVariantConst>(), m));
  assert(m.valid && m.year == 2026 && m.month == 10 && m.dayCount == 31 && m.startWeekday == 4);
  const planner::CalendarDay* d27 = m.day(27);
  assert(d27 && d27->present && d27->tasks == 4 && d27->events == 2 && d27->done == 3 && d27->ai == 2 &&
         d27->mixed == 2 && d27->important == 1 && d27->focusMinutes == 185 && d27->open() == 6);
  assert(m.day(1)->done == 2 && !m.day(2)->present && m.day(2)->open() == 0);
  assert(m.day(31)->tasks == 0 && m.day(31)->events == 0xFFFF);  // clamped
  assert(!m.day(0) && !m.day(32) && m.holds(planner::Date{2026, 10, 5}) && !m.holds(planner::Date{2026, 11, 1}));
  // Load squares: done filled first, open hollow, at most four.
  planner::Load l = planner::loadOf(*d27);
  assert(l.filled == 3 && l.hollow == 1);
  l = planner::loadOf(*m.day(1));
  assert(l.filled == 2 && l.hollow == 1);
  planner::CalendarDay open;
  open.tasks = 2;
  l = planner::loadOf(open);
  assert(l.filled == 0 && l.hollow == 2);
  assert(planner::loadOf(planner::CalendarDay{}).filled == 0 && planner::loadOf(planner::CalendarDay{}).hollow == 0);
  // Without startWeekday it is computed; a bad month is rejected; Feb in a leap year has 29 days.
  assert(!deserializeJson(doc, R"({"month": "2024-02", "days": []})"));
  assert(planner::parseCalendarMonth(doc.as<JsonVariantConst>(), m) && m.startWeekday == 4 && m.dayCount == 29);
  for (const char* bad : {R"({"days": []})", R"({"month": "2026-13"})", R"({"month": "2026-1"})", "[]"}) {
    assert(!deserializeJson(doc, bad));
    assert(!planner::parseCalendarMonth(doc.as<JsonVariantConst>(), m) && !m.valid);
  }
}

void calendarDay() {
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({"day": "2026-10-27", "label": "今天", "sections": [
    {"title": "等你确认", "rows": [{"id": "r1", "kind": "task", "title": "拆成 3 步", "origin": "ai", "needsReview": true}]},
    {"title": "日程", "rows": [{"id": "e1", "kind": "event", "title": "周会", "time": "16:00", "origin": "human"},
                              {"id": "brief:2026-10-27:evening", "kind": "job", "job": "brief", "title": "BoBo 晚报",
                               "status": "todo", "origin": "ai", "time": "18:00"},
                              {"id": "e0", "kind": "event", "title": "早会", "time": "09:00"}]},
    {"title": "待办", "rows": [{"id": "t1", "kind": "task", "title": "订高铁", "origin": "human"},
                              {"id": "t2", "kind": "task", "title": "写周报", "time": "17:00", "status": "doing", "origin": "mixed"}]},
    {"title": "完成", "rows": [{"id": "d1", "kind": "task", "title": "交房租", "status": "done", "origin": "human"},
                              {"id": "brief:2026-10-27:morning", "kind": "job", "title": "BoBo 早报", "status": "done",
                               "origin": "ai", "time": "07:30", "text": "早"}]}
  ]})"));
  planner::DayView v;
  assert(planner::parseDayView(doc.as<JsonVariantConst>(), v));
  assert(v.valid && v.day == "2026-10-27" && v.label == "今天" && v.count() == 8);
  assert(v.review.size() == 1 && v.review[0].id == "r1");
  // Open rows in agenda order: by time (jobs among them), untimed last.
  std::string open;
  for (const auto& r : v.open) open += r.id + ",";
  assert(open == "e0,e1,t2,brief:2026-10-27:evening,t1,");
  assert(v.done.size() == 2 && v.done[1].job && v.done[1].text == "早");
  // The chips count all three groups by the shape a row shows.
  assert(planner::countFor(v, planner::OriginFilter::All) == 8);
  assert(planner::countFor(v, planner::OriginFilter::Human) == 4);  // e1, e0 (no origin), t1, d1
  assert(planner::countFor(v, planner::OriginFilter::Ai) == 2);     // the two briefs
  assert(planner::countFor(v, planner::OriginFilter::Mixed) == 2);  // r1 (a proposal) and t2
  // Rows are filed by their own fields, whatever the section says; no day, no view.
  assert(!deserializeJson(doc, R"({"day": "2026-10-28", "sections": [{"title": "日程", "rows": [
    {"id": "x", "title": "做完了", "status": "done"}, {"id": "y", "title": "提议", "needsReview": true},
    {"title": ""}]}]})"));
  assert(planner::parseDayView(doc.as<JsonVariantConst>(), v) && v.done.size() == 1 && v.review.size() == 1 &&
         v.open.empty());
  assert(!deserializeJson(doc, R"({"label": "x", "sections": []})"));
  assert(!planner::parseDayView(doc.as<JsonVariantConst>(), v) && !v.valid);
  // A doing row may carry startedAt (专注中 · N 分钟).
  assert(!deserializeJson(doc, R"({"day": "2026-10-27", "sections": [{"title": "待办", "rows": [
    {"id": "t", "title": "写周报", "status": "doing", "startedAt": 1793030000}]}]})"));
  assert(planner::parseDayView(doc.as<JsonVariantConst>(), v) && v.open.size() == 1 &&
         v.open[0].startedAt == 1793030000u && planner::stateOf(v.open[0]) == planner::GlyphState::Doing);
}

void todayJobs() {
  // BoBo's jobs inside today's lists: □ rows at their time, never a check target's item.
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({"day": "2026-10-27", "counts": {"tasks": 2, "events": 1},
    "events": [{"id": "e1", "kind": "event", "title": "周会", "time": "16:00"}],
    "tasks": [{"id": "t1", "title": "无时间"},
              {"id": "brief:2026-10-27:evening", "kind": "job", "job": "brief", "title": "BoBo 晚报",
               "status": "todo", "origin": "ai", "time": "21:00", "meta": "18:00 以后"},
              {"id": "brief:2026-10-27:morning", "kind": "job", "title": "BoBo 早报", "status": "done",
               "origin": "ai", "time": "07:30", "text": "早上好。"}]})"));
  planner::Today t;
  assert(planner::parseToday(doc.as<JsonVariantConst>(), t));
  const planner::Row& evening = t.taskRows[1];
  assert(evening.job && !evening.event && planner::glyphOf(evening) == planner::Glyph::Ai && evening.text.empty());
  assert(t.taskRows[2].job && t.taskRows[2].text == "早上好。" && t.taskRows[2].done());
  std::string order;
  for (const auto& e : planner::todayAgenda(t, {}, 10)) order += e.row->id + ",";
  // Open rows by time, then what BoBo has already delivered.
  assert(order == "e1,brief:2026-10-27:evening,t1,brief:2026-10-27:morning,");
}

void todayJobRows() {
  // GET planner/today ships BoBo's jobs in their own array, outside the counts (API.md 6.6).
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({"day": "2026-10-27", "counts": {"tasks": 2, "events": 1, "done": 1},
    "focus": {"id": "f", "title": "报名雅思考试", "status": "todo"},
    "events": [{"id": "e1", "kind": "event", "title": "周会", "time": "16:00"}],
    "tasks": [{"id": "t1", "title": "无时间"},
              {"id": "brief:2026-10-27:evening", "kind": "job", "title": "BoBo 晚报", "status": "todo", "time": "18:00"}],
    "jobRows": [{"id": "brief:2026-10-27:morning", "kind": "job", "job": "brief", "briefKind": "morning",
                 "title": "BoBo 早报", "star": 1, "status": "done", "origin": "ai", "needsReview": false,
                 "event": false, "time": "08:12", "text": "早上好。", "meta": "08:12 已送达"},
                {"id": "brief:2026-10-27:evening", "kind": "job", "title": "BoBo 晚报", "status": "todo",
                 "origin": "ai", "time": "18:00"},
                {"id": "brief:2026-10-27:day", "title": "BoBo 午间", "status": "todo", "time": "12:30"}]})"));
  planner::Today t;
  assert(planner::parseToday(doc.as<JsonVariantConst>(), t));
  assert(t.jobRows.size() == 3 && t.taskRows.size() == 2 && t.eventRows.size() == 1);
  const planner::Row& morning = t.jobRows[0];
  assert(morning.job && !morning.event && morning.origin == planner::Origin::Ai && morning.time == "08:12" &&
         morning.done() && morning.text == "早上好。" && planner::glyphOf(morning) == planner::Glyph::Ai &&
         planner::stateOf(morning) == planner::GlyphState::Done);
  // Whatever the row says, a jobRows entry is BoBo's job (no kind / origin given here).
  const planner::Row& midday = t.jobRows[2];
  assert(midday.job && midday.origin == planner::Origin::Ai && midday.text.empty() && !midday.done());
  // Jobs never count: 3 left (2 tasks + 1 event), 4 in all.
  assert(planner::todayLeft(t) == 3 && planner::todayTotal(t) == 4);
  auto order = [&](const std::vector<std::string>& shown, const size_t limit) {
    std::string out;
    for (const auto& e : planner::todayAgenda(t, shown, limit)) out += e.row->id + ",";
    return out;
  };
  // Open rows by time (the 晚报 once, though it also came in tasks), untimed in order with the
  // focus row (the slot does not show it), then the delivered 早报.
  assert(order({}, 10) == "brief:2026-10-27:day,e1,brief:2026-10-27:evening,t1,f,brief:2026-10-27:morning,");
  // The slot shows the focus and the morning brief: neither repeats below.
  assert(order({"f", "brief:2026-10-27:morning"}, 10) == "brief:2026-10-27:day,e1,brief:2026-10-27:evening,t1,");
  // A short list drops the delivered job first.
  assert(order({}, 5) == "brief:2026-10-27:day,e1,brief:2026-10-27:evening,t1,f,");
  // Old snapshots without jobRows parse as before.
  JsonDocument old;
  assert(!deserializeJson(old, R"({"day": "2026-10-27", "tasks": [{"id": "t1", "title": "a"}]})"));
  assert(planner::parseToday(old.as<JsonVariantConst>(), t) && t.jobRows.empty() && t.taskRows.size() == 1);
}

void todayOpen() {
  // The free-day line is only for a day with nothing open: not when the focus slot holds it all.
  planner::Today t;
  auto open = [&](const char* json) {
    JsonDocument doc;
    assert(!deserializeJson(doc, json));
    assert(planner::parseToday(doc.as<JsonVariantConst>(), t));
    return planner::todayHasOpen(t);
  };
  // Truly free: nothing counted or listed; the 早报 BoBo delivered does not make it busy.
  assert(!open(R"({"day": "2026-10-27", "counts": {"tasks": 0, "events": 0, "done": 2},
    "jobRows": [{"id": "brief:2026-10-27:morning", "status": "done", "time": "08:00", "text": "早上好。"}]})"));
  assert(!open(R"({"day": "2026-10-27"})"));
  // Counted items (all of them may sit in the slot: the focus and BoBo's picks).
  assert(open(R"({"day": "2026-10-27", "counts": {"tasks": 3, "events": 0}, "focus": {"id": "f", "title": "a"},
    "brief": {"kind": "morning", "text": "x", "day": "2026-10-27", "items": [{"id": "f", "title": "a"}]}})"));
  // Without counts (an old snapshot): a listed row, the focus, BoBo's picks for today.
  assert(open(R"({"day": "2026-10-27", "tasks": [{"id": "t1", "title": "a"}]})"));
  assert(open(R"({"day": "2026-10-27", "focus": {"id": "f", "title": "a", "status": "doing"}})"));
  assert(open(R"({"day": "2026-10-27", "brief": {"text": "x", "items": [{"id": "t1", "title": "a"}]}})"));
  // ...but not yesterday's picks, a finished focus, or done rows.
  assert(!open(
      R"({"day": "2026-10-27", "brief": {"text": "x", "day": "2026-10-26", "items": [{"id": "t1", "title": "a"}]}})"));
  assert(!open(R"({"day": "2026-10-27", "focus": {"id": "f", "title": "a", "status": "done"},
    "tasks": [{"id": "t1", "title": "a", "status": "done"}]})"));
  // A job BoBo has yet to do (the 18:00 晚报) or a due reminder card keeps the day open.
  assert(open(
      R"({"day": "2026-10-27", "jobRows": [{"id": "brief:2026-10-27:evening", "status": "todo", "time": "18:00"}]})"));
  assert(open(R"({"day": "2026-10-27", "cards": [{"id": "c1", "title": "吃药"}]})"));
  planner::Today invalid;
  assert(!planner::todayHasOpen(invalid));
}

void todayAsks() {
  // A2-2: BoBo's questions (`asks`, newest first): at most 3, each opening its item's conversation.
  JsonDocument doc;
  assert(!deserializeJson(doc, R"({
    "day": "2026-10-27", "counts": {"tasks": 1, "events": 0, "asks": 5},
    "cards": [{"id": "c1", "title": "吃药", "options": [{"key": "done", "label": "吃了"}]}],
    "tasks": [{"id": "11111111-2222-3333-4444-555555555555", "title": "订机票", "turn": "me"},
              {"id": "t2", "title": "写周报", "time": "18:00"}],
    "asks": [{"id": "11111111-2222-3333-4444-555555555555", "title": "订机票", "question": "订哪一天的？",
              "choices": [{"id": "1", "label": "周五"}, {"id": "2", "label": "周六"}, {"id": "3", "label": "a"},
                          {"id": "4", "label": "b"}, {"id": "5", "label": "c"}],
              "messageId": 9007199254740993, "time": "09:30", "at": "2026-10-27T01:30:00Z"},
             {"title": "没有编号", "question": "?"},
             {"id": "a2", "title": "生日礼物", "question": "预算多少？", "choices": [], "messageId": "42",
              "time": "昨天"},
             {"id": "a3", "question": "q3", "messageId": 3},
             {"id": "a4", "question": "q4", "messageId": 4}]
  })"));
  planner::Today t;
  assert(planner::parseToday(doc.as<JsonVariantConst>(), t));
  assert(t.asks.size() == planner::kMaxAsks && t.askCount == 5);
  const planner::Ask& a = t.asks[0];
  assert(a.id == "11111111-2222-3333-4444-555555555555" && a.title == "订机票" && a.question == "订哪一天的？");
  assert(a.time == "09:30" && a.at == "2026-10-27T01:30:00Z" && a.messageId == 9007199254740993ULL);
  assert(a.choices.size() == planner::kMaxAskChoices && a.choices[0].key == "1" && a.choices[0].label == "周五" &&
         a.choices[3].key == "4");
  // The one without an id is skipped; a string message id still reads.
  assert(t.asks[1].id == "a2" && t.asks[1].messageId == 42 && t.asks[1].choices.empty() && t.asks[1].time == "昨天");
  assert(t.asks[2].id == "a3" && t.asks[2].messageId == 3);
  // The questions lead the time list, then the cards; the item asked about is not listed twice.
  auto ids = [](const std::vector<planner::AgendaEntry>& entries) {
    std::string out;
    for (const auto& e : entries)
      out += (out.empty() ? "" : ",") + (e.ask ? "ask:" + e.ask->id : e.card ? "card:" + e.card->id : e.row->id);
    return out;
  };
  assert(ids(planner::todayAgenda(t, {}, 10)) ==
         "ask:11111111-2222-3333-4444-555555555555,ask:a2,ask:a3,card:c1,t2");
  assert(ids(planner::todayAgenda(t, {}, 2)) == "ask:11111111-2222-3333-4444-555555555555,ask:a2");
  // A question alone keeps the day open; old clouds send none.
  planner::Today only;
  JsonDocument one;
  assert(!deserializeJson(one, R"({"day": "2026-10-27", "asks": [{"id": "a1", "question": "q"}]})"));
  assert(planner::parseToday(one.as<JsonVariantConst>(), only) && planner::todayHasOpen(only) && only.askCount == 1);
  const planner::Today old = parsed(kLegacy);
  assert(old.asks.empty() && old.askCount == 0);
}

void cachePrune() {
  using planner::Date;
  const Date today{2026, 10, 27};
  std::vector<std::string> files = {"today.json", "items-later.json", "cal-day-bad.json",
                                    "cal-day-2026-10-27.json.tmp"};
  for (const char* d : {"2026-10-20", "2026-10-25", "2026-10-26", "2026-10-27", "2026-10-28", "2026-10-29",
                        "2026-11-03", "2026-12-24", "2025-01-01"})
    files.push_back(std::string("cal-day-") + d + ".json");
  for (const char* m : {"2026-08", "2026-09", "2026-10", "2026-11", "2026-12", "2025-10"})
    files.push_back(std::string("cal-month-") + m + ".json");
  auto pruned = [&](const std::string& written) {
    auto out = planner::cachesToPrune(files, written, today);
    std::sort(out.begin(), out.end());
    std::string joined;
    for (const auto& n : out) joined += n + ",";
    return joined;
  };
  // Six days nearest today stay (25..29 and 20 tie-broken against 11-03: 7 days each, newer first);
  // four months nearest October; other files are never touched.
  assert(pruned("cal-day-2026-10-27.json") ==
         "cal-day-2025-01-01.json,cal-day-2026-10-20.json,cal-day-2026-12-24.json,"
         "cal-month-2025-10.json,cal-month-2026-08.json,");
  // The file just written always stays, even far from today.
  assert(pruned("cal-day-2025-01-01.json") ==
         "cal-day-2026-10-20.json,cal-day-2026-11-03.json,cal-day-2026-12-24.json,"
         "cal-month-2025-10.json,cal-month-2026-08.json,");
  assert(pruned("cal-month-2025-10.json").find("cal-month-2025-10.json") == std::string::npos);
  // Within the limits nothing goes; without a clock the written file's date anchors.
  assert(planner::cachesToPrune({"cal-day-2026-10-27.json", "cal-month-2026-10.json"}, "cal-day-2026-10-27.json", today)
             .empty());
  auto noClock = planner::cachesToPrune(files, "cal-day-2026-12-24.json", Date{});
  assert(std::find(noClock.begin(), noClock.end(), "cal-day-2026-12-24.json") == noClock.end());
  assert(std::find(noClock.begin(), noClock.end(), "cal-day-2025-01-01.json") != noClock.end());
  // Paths to cache names.
  assert(planner::calendarCacheName("calendar?day=2026-10-27") == "cal-day-2026-10-27");
  assert(planner::calendarCacheName("calendar?month=2026-10") == "cal-month-2026-10");
  assert(planner::calendarCacheName("calendar").empty() && planner::calendarCacheName("today").empty());
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  if (test == "row-fields")
    rowFields();
  else if (test == "glyph-kind")
    glyphKind();
  else if (test == "agenda-order")
    agendaOrder();
  else if (test == "dates")
    dates();
  else if (test == "calendar-month")
    calendarMonth();
  else if (test == "calendar-day")
    calendarDay();
  else if (test == "today-jobs")
    todayJobs();
  else if (test == "today-job-rows")
    todayJobRows();
  else if (test == "today-open")
    todayOpen();
  else if (test == "today-asks")
    todayAsks();
  else if (test == "cache-prune")
    cachePrune();
  else if (test == "parse-legacy")
    parseLegacy();
  else if (test == "parse-v2")
    parseV2();
  else if (test == "parse-heat")
    parseHeat();
  else if (test == "parse-optional")
    parseOptional();
  else if (test == "focus-order")
    focusOrder();
  else if (test == "focus-signals")
    focusSignals();
  else if (test == "focus-clock")
    focusClock();
  else if (test == "settings")
    settings();
  else if (test == "state")
    state();
  else
    assert(false);
  std::fflush(nullptr);
  return 0;
}
