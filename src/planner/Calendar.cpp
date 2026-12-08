#include "Calendar.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "planner/Agenda.h"

namespace planner {
namespace {

// Days since 1970-01-01 (Howard Hinnant's days_from_civil) and back.
int daysFromCivil(int y, const int m, const int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const int yoe = y - era * 400;
  const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

Date civilFromDays(int z) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const int doe = z - era * 146097;
  const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int mp = (5 * doy + 2) / 153;
  Date out;
  out.day = doy - (153 * mp + 2) / 5 + 1;
  out.month = mp + (mp < 10 ? 3 : -9);
  out.year = yoe + era * 400 + (out.month <= 2);
  return out;
}

bool digits(const char* text, const int count, int& out) {
  out = 0;
  for (int i = 0; i < count; ++i) {
    if (text[i] < '0' || text[i] > '9') return false;
    out = out * 10 + (text[i] - '0');
  }
  return true;
}

uint16_t count(JsonVariantConst v) { return static_cast<uint16_t>(std::clamp<int>(v | 0, 0, 0xFFFF)); }

}  // namespace

bool operator==(const Date& a, const Date& b) { return a.year == b.year && a.month == b.month && a.day == b.day; }

int compare(const Date& a, const Date& b) {
  if (a.year != b.year) return a.year < b.year ? -1 : 1;
  if (a.month != b.month) return a.month < b.month ? -1 : 1;
  if (a.day != b.day) return a.day < b.day ? -1 : 1;
  return 0;
}

int daysInMonth(const int year, const int month) {
  static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return kDays[month - 1] + (month == 2 && leap ? 1 : 0);
}

bool parseDate(const char* text, Date& out) {
  if (!text || strlen(text) != 10 || text[4] != '-' || text[7] != '-') return false;
  Date d;
  if (!digits(text, 4, d.year) || !digits(text + 5, 2, d.month) || !digits(text + 8, 2, d.day)) return false;
  if (d.year < 1970 || d.month < 1 || d.month > 12 || d.day < 1 || d.day > daysInMonth(d.year, d.month)) return false;
  out = d;
  return true;
}

std::string formatDate(const Date& date) {
  char text[16];
  snprintf(text, sizeof(text), "%04d-%02d-%02d", date.year, date.month, date.day);
  return text;
}

std::string formatMonth(const int year, const int month) {
  char text[12];
  snprintf(text, sizeof(text), "%04d-%02d", year, month);
  return text;
}

int weekday(const Date& date) {
  // 1970-01-01 was a Thursday (4).
  const int days = daysFromCivil(date.year, date.month, date.day);
  return ((days % 7 + 7) % 7 + 3) % 7 + 1;
}

Date addDays(const Date& date, const int days) {
  return civilFromDays(daysFromCivil(date.year, date.month, date.day) + days);
}

Date weekStart(const Date& date) { return addDays(date, 1 - weekday(date)); }

Date addMonths(const Date& date, const int delta) {
  const int index = date.year * 12 + (date.month - 1) + delta;
  Date out;
  out.year = index / 12;
  out.month = index % 12 + 1;
  out.day = 1;
  return out;
}

uint32_t parseIsoUtc(const char* text) {
  if (!text || strlen(text) < 17 || text[10] != 'T' || text[13] != ':') return 0;
  char day[11];
  memcpy(day, text, 10);
  day[10] = 0;
  Date date;
  int hour = 0, minute = 0, second = 0;
  if (!parseDate(day, date) || !digits(text + 11, 2, hour) || !digits(text + 14, 2, minute)) return 0;
  const char* rest = text + 16;
  if (*rest == ':') {
    if (!digits(rest + 1, 2, second)) return 0;
    rest += 3;
    if (*rest == '.')
      for (++rest; *rest >= '0' && *rest <= '9'; ++rest) {
      }
  }
  if (strcmp(rest, "Z") != 0 || hour > 23 || minute > 59 || second > 60) return 0;
  const int64_t days = daysFromCivil(date.year, date.month, date.day);
  return static_cast<uint32_t>(days * 86400 + hour * 3600 + minute * 60 + second);
}

bool parseCalendarMonth(JsonVariantConst v, CalendarMonth& out) {
  out.valid = false;
  const char* month = v["month"] | "";
  Date first;
  char day1[16];
  snprintf(day1, sizeof(day1), "%.7s-01", month);
  if (strlen(month) != 7 || !parseDate(day1, first)) return false;
  out.year = first.year;
  out.month = first.month;
  out.dayCount = daysInMonth(first.year, first.month);
  const int start = v["startWeekday"] | 0;
  out.startWeekday = start >= 1 && start <= 7 ? start : weekday(first);
  for (auto& d : out.days) d = CalendarDay{};
  for (JsonVariantConst d : v["days"].as<JsonArrayConst>()) {
    Date date;
    if (!parseDate(d["date"] | "", date) || date.year != out.year || date.month != out.month) continue;
    CalendarDay& day = out.days[date.day - 1];
    day.tasks = count(d["tasks"]);
    day.events = count(d["events"]);
    day.done = count(d["done"]);
    day.ai = count(d["ai"]);
    day.mixed = count(d["mixed"]);
    day.important = count(d["important"]);
    day.focusMinutes = count(d["focusMinutes"]);
    day.present = true;
  }
  out.valid = true;
  return true;
}

Load loadOf(const CalendarDay& day) {
  Load load;
  load.filled = std::min<int>(day.done, kLoadMax);
  load.hollow = std::min(day.open(), kLoadMax - load.filled);
  return load;
}

bool parseDayView(JsonVariantConst v, DayView& out) {
  out = DayView{};
  Date date;
  if (!parseDate(v["day"] | "", date)) return false;
  out.day = v["day"] | "";
  out.label = v["label"] | "";
  for (JsonVariantConst section : v["sections"].as<JsonArrayConst>()) {
    for (JsonVariantConst r : section["rows"].as<JsonArrayConst>()) {
      Row row;
      parseRow(r, row);
      if (row.id.empty() && row.title.empty()) continue;
      auto& list = row.done() ? out.done : row.needsReview ? out.review : out.open;
      list.push_back(std::move(row));
    }
  }
  sortAgenda(out.open);
  out.valid = true;
  return true;
}

std::string calendarCacheName(const std::string& path) {
  static constexpr const char* kDay = "calendar?day=";
  static constexpr const char* kMonth = "calendar?month=";
  if (path.rfind(kDay, 0) == 0) return "cal-day-" + path.substr(strlen(kDay));
  if (path.rfind(kMonth, 0) == 0) return "cal-month-" + path.substr(strlen(kMonth));
  return {};
}

std::vector<std::string> cachesToPrune(const std::vector<std::string>& files, const std::string& written,
                                       const Date& today) {
  struct Cache {
    std::string name;
    int at;  // days (day caches) or months (month caches) since the epoch
  };
  static constexpr const char* kSuffix = ".json";
  // A cal-day (month = false) / cal-month file's date, or false for anything else.
  auto dateOf = [](const std::string& name, const bool month, Date& d) {
    const std::string prefix = month ? "cal-month-" : "cal-day-";
    const size_t keyLen = month ? 7 : 10;
    if (name.size() != prefix.size() + keyLen + strlen(kSuffix) || name.rfind(prefix, 0) != 0 ||
        name.compare(name.size() - strlen(kSuffix), strlen(kSuffix), kSuffix) != 0)
      return false;
    std::string key = name.substr(prefix.size(), keyLen);
    if (month) key += "-01";
    return parseDate(key.c_str(), d);
  };
  auto index = [](const Date& d, const bool month) {
    return month ? d.year * 12 + d.month - 1 : daysFromCivil(d.year, d.month, d.day);
  };
  // Without a clock, the date of the file just written anchors (else the newest win).
  Date ref = today;
  if (!ref.valid() && !dateOf(written, false, ref) && !dateOf(written, true, ref)) ref = Date{9999, 12, 31};
  std::vector<std::string> prune;
  for (const bool month : {false, true}) {
    const int anchor = index(ref, month);
    std::vector<Cache> caches;
    for (const auto& name : files) {
      Date d;
      if (dateOf(name, month, d)) caches.push_back({name, index(d, month)});
    }
    // The file just written first, then nearest the anchor, newer first on a tie.
    std::stable_sort(caches.begin(), caches.end(), [&](const Cache& a, const Cache& b) {
      if ((a.name == written) != (b.name == written)) return a.name == written;
      const int da = std::abs(a.at - anchor), db = std::abs(b.at - anchor);
      return da != db ? da < db : a.at > b.at;
    });
    const size_t keep = month ? kMonthCachesKept : kDayCachesKept;
    for (size_t i = keep; i < caches.size(); ++i) prune.push_back(caches[i].name);
  }
  return prune;
}

bool passes(const Row& row, const OriginFilter filter) {
  if (filter == OriginFilter::All) return true;
  const Origin origin = row.needsReview ? Origin::Mixed : row.job ? Origin::Ai : row.origin;
  switch (filter) {
    case OriginFilter::Human:
      return origin == Origin::Human;
    case OriginFilter::Ai:
      return origin == Origin::Ai;
    default:
      return origin == Origin::Mixed;
  }
}

int countFor(const DayView& view, const OriginFilter filter) {
  int n = 0;
  for (const auto* list : {&view.review, &view.open, &view.done})
    for (const Row& row : *list) n += passes(row, filter) ? 1 : 0;
  return n;
}

}  // namespace planner
