#pragma once

#include <cstdint>

namespace planner {
struct Today;
}

// What the Today page's focus slot shows (docs/today-v2-design.md, "Focus
// slot"). The user's choice is SETTINGS.todayFocus; 自动 resolves on every draw
// from the day's snapshot, the reading clock and the local time.
namespace todayfocus {

// 正在读 / 先做这一件 / BoBo 今日 / 下一个日程 (the last only ever from 自动).
enum class Mode : uint8_t { Reading, Task, Brief, NextEvent };

// 自动 shows the next event once it starts within this many minutes...
constexpr int kNextEventMinutes = 30;
// ...the book when one was closed this recently...
constexpr uint32_t kRecentReadSeconds = 60 * 60;
// ...and BoBo's brief before this local hour.
constexpr int kBriefBeforeHour = 11;

struct Signals {
  bool signedIn = false;
  bool hasBook = false;       // a current book to show
  bool hasFocus = false;      // the cloud picked a task to do first
  bool focusDoing = false;    // ...and it is in progress
  int nextEventMinutes = -1;  // until the next event today starts, -1 none
  bool readRecently = false;  // a book was closed within kRecentReadSeconds
  int localHour = -1;         // 0..23, -1 when the clock is not trusted
  bool hasBrief = false;      // BoBo's brief for this day
};

// choice: SETTINGS.todayFocus (CrossPointSettings::TODAY_FOCUS); out-of-range
// values count as 自动.
Mode resolve(uint8_t choice, const Signals& signals);

// The signals of a snapshot taken at today.ts, as of `now` (epoch seconds, 0
// unknown). localHour outside 0..23 means unknown.
Signals signalsFor(const planner::Today& today, bool signedIn, bool hasBook, bool readRecently, uint32_t now,
                   int localHour);

// What is left of a `minutes` wait reported at snapshotTs, as of now; -1 when
// it is unknown or has passed. Without both times the reported wait stands.
int minutesLeft(int minutes, uint32_t snapshotTs, uint32_t now);

// lastReadAt (epoch seconds, 0 never) lies within kRecentReadSeconds before now.
bool readWithin(uint32_t lastReadAt, uint32_t now);

// The reading clock. The reader calls noteReadingEnded() on exit, before it
// saves APP_STATE (which persists lastReadAt). While the clock is not trusted
// this boot still keeps a monotonic stamp.
void noteReadingEnded();
bool readRecently();
// Local hour from the trusted clock, -1 when unknown.
int localHour();

}  // namespace todayfocus
