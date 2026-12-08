#include "TodayFocus.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)

#include <algorithm>
#include <ctime>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "planner/Planner.h"
#include "util/TimeUtils.h"
#include <bobo/time.h>
namespace todayfocus {
namespace {
// millis() when the reader last closed this boot, 0 never. Deep sleep resets
// it with the chip; it only stands in while the clock is not trusted.
uint32_t readEndedMs = 0;
}  // namespace

Mode resolve(const uint8_t choice, const Signals& s) {
  // Signed out there is no day to show, only the book.
  if (!s.signedIn && s.hasBook) return Mode::Reading;
  switch (choice) {
    case CrossPointSettings::TODAY_FOCUS_READING:
      return Mode::Reading;
    case CrossPointSettings::TODAY_FOCUS_TASK:
      return Mode::Task;
    case CrossPointSettings::TODAY_FOCUS_BRIEF:
      return Mode::Brief;
    default:
      break;
  }
  if (s.hasFocus && s.focusDoing) return Mode::Task;
  if (s.nextEventMinutes >= 0 && s.nextEventMinutes <= kNextEventMinutes) return Mode::NextEvent;
  // A book closed recently but since removed has nothing to show.
  if (s.readRecently && s.hasBook) return Mode::Reading;
  if (s.hasBrief && s.localHour >= 0 && s.localHour < kBriefBeforeHour) return Mode::Brief;
  if (s.hasFocus) return Mode::Task;
  return s.hasBook ? Mode::Reading : Mode::Brief;
}

int minutesLeft(const int minutes, const uint32_t snapshotTs, const uint32_t now) {
  if (minutes < 0) return -1;
  if (!snapshotTs || !now || now <= snapshotTs) return minutes;
  const uint32_t elapsed = (now - snapshotTs) / 60;
  return elapsed > static_cast<uint32_t>(minutes) ? -1 : minutes - static_cast<int>(elapsed);
}

bool readWithin(const uint32_t lastReadAt, const uint32_t now) {
  return lastReadAt != 0 && now >= lastReadAt && now - lastReadAt <= kRecentReadSeconds;
}

Signals signalsFor(const planner::Today& today, const bool signedIn, const bool hasBook, const bool readRecently,
                   const uint32_t now, const int localHour) {
  Signals s;
  s.signedIn = signedIn;
  s.hasBook = hasBook;
  s.readRecently = readRecently;
  s.localHour = localHour >= 0 && localHour < 24 ? localHour : -1;
  if (!today.valid) return s;
  s.hasFocus = today.hasFocus;
  s.focusDoing = today.hasFocus && today.focus.status == "doing";
  if (today.nextEvent.valid) s.nextEventMinutes = minutesLeft(today.nextEvent.minutes, today.ts, now);
  // A brief written for another day (a stale cache) does not count.
  s.hasBrief = today.brief.valid && (today.brief.day.empty() || today.brief.day == today.day);
  return s;
}

void noteReadingEnded() {
  APP_STATE.lastReadAt = TimeUtils::getCurrentValidTimestamp();
  readEndedMs = std::max<uint32_t>(1, bobo::time::millis());
}

bool readRecently() {
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  if (now && APP_STATE.lastReadAt) return readWithin(APP_STATE.lastReadAt, now);
  return readEndedMs != 0 && bobo::time::millis() - readEndedMs <= kRecentReadSeconds * 1000UL;
}

int localHour() {
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  std::tm local{};
  return now && TimeUtils::getLocalDateTime(now, local) ? local.tm_hour : -1;
}

}  // namespace todayfocus
