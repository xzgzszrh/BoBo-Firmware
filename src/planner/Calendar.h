#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <string>
#include <vector>

#include "planner/Planner.h"

// 事项's 日 / 月 layers from GET planner/calendar (bobo-cloud docs/API.md 6.6
// "月历"): ?month=YYYY-MM summarises each day, ?day=YYYY-MM-DD lists one day.
// Dates are the cloud's planner days (the user's time zone and day start).
namespace planner {

// A civil date, proleptic Gregorian.
struct Date {
  int year = 0, month = 0, day = 0;
  bool valid() const { return year > 0 && month >= 1 && month <= 12 && day >= 1; }
};
bool operator==(const Date& a, const Date& b);
int compare(const Date& a, const Date& b);  // <0, 0, >0
int daysInMonth(int year, int month);
// "YYYY-MM-DD"; false (out untouched) for anything else or a day the month does not have.
bool parseDate(const char* text, Date& out);
// "YYYY-MM-DD" / "YYYY-MM".
std::string formatDate(const Date& date);
std::string formatMonth(int year, int month);
// 1 = Monday .. 7 = Sunday.
int weekday(const Date& date);
Date addDays(const Date& date, int days);
// The Monday on or before date (事项's weeks start on Monday).
Date weekStart(const Date& date);
// First of the month `delta` months away.
Date addMonths(const Date& date, int delta);
// "YYYY-MM-DDTHH:MM[:SS[.fff]]Z" (the cloud's toISOString) as epoch seconds, 0 when malformed.
uint32_t parseIsoUtc(const char* text);

// One day of the month summary: open tasks / events, items done, BoBo's (ai,
// incl. delivered briefs) and shared (mixed) items, open important items.
struct CalendarDay {
  uint16_t tasks = 0, events = 0, done = 0, ai = 0, mixed = 0, important = 0;
  uint16_t focusMinutes = 0;
  bool present = false;  // the cloud listed this day
  int open() const { return tasks + events; }
};

struct CalendarMonth {
  bool valid = false;
  int year = 0, month = 0;
  int startWeekday = 1;  // weekday of the 1st, 1 = Monday .. 7 = Sunday
  int dayCount = 0;
  CalendarDay days[31];
  // Day 1..dayCount, nullptr outside the month.
  const CalendarDay* day(int d) const { return valid && d >= 1 && d <= dayCount ? &days[d - 1] : nullptr; }
  bool holds(const Date& date) const { return valid && date.year == year && date.month == month; }
};
// Needs `month`; days outside it or malformed are skipped, counts clamp at 0.
bool parseCalendarMonth(JsonVariantConst v, CalendarMonth& out);

// Load squares under a day (week strip, month grid): one per item up to
// kLoadMax, the done ones filled (they come first), the open ones hollow.
constexpr int kLoadMax = 4;
struct Load {
  int filled = 0, hollow = 0;
};
Load loadOf(const CalendarDay& day);

// One day's rows (?day=): BoBo's proposals waiting for a yes, the open items
// with BoBo's jobs in agenda order (time first), and what got done.
struct DayView {
  bool valid = false;
  std::string day, label;
  std::vector<Row> review, open, done;
  int count() const { return static_cast<int>(review.size() + open.size() + done.size()); }
};
// Needs `day`; rows are filed by their own fields, not the section titles.
bool parseDayView(JsonVariantConst v, DayView& out);

// SD caches of the calendar views (cal-day-YYYY-MM-DD.json, cal-month-YYYY-MM.json)
// kept after a write: the file just written, then the ones nearest `today`
// (the window 事项 opens on), newer first on a tie. The card keeps no usable
// modification times (no FAT clock), so nearness stands in for recency.
constexpr size_t kDayCachesKept = 6, kMonthCachesKept = 4;
// Of the file names in the cache directory, the calendar caches to delete.
// Other names, and calendar names that do not parse, are left alone.
std::vector<std::string> cachesToPrune(const std::vector<std::string>& files, const std::string& written,
                                       const Date& today);
// The cache file a calendar request is kept in: "calendar?day=2026-10-27" ->
// "cal-day-2026-10-27" (cacheName) / "cal-day-2026-10-27.json" (file name), "" for other paths.
std::string calendarCacheName(const std::string& path);

// The origin filter chips (全部 / ○我 / □BoBo / ◇一起): which rows a chip keeps.
enum class OriginFilter : uint8_t { All, Human, Ai, Mixed };
bool passes(const Row& row, OriginFilter filter);
// Rows of the day the chip would show (all three groups).
int countFor(const DayView& view, OriginFilter filter);

}  // namespace planner
