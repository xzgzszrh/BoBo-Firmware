#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "Planner.h"

// The device's own copy of the planner table (bobo-cloud docs/API.md 6.6 `sync`).
// A tap changes this table at once and queues the operation with its time; one
// request later sends the queue and takes the cloud's table back. The cloud
// keeps its own table and merges by time (the later change to an item wins).
// The table lives in PSRAM as the cloud sent it; pages read the rows they draw.
namespace planner {

// One thing in the table: the cloud's row plus the raw times, so the device
// can tell "today / overdue / in 2 hours" without the cloud.
struct Item : Row {
  uint32_t due = 0, start = 0, doneAt = 0, fromAt = 0;  // epoch seconds, 0 = none
  std::string planned;    // YYYY-MM-DD, empty = no day
  std::string firstStep;  // BoBo's "start with this"
  std::string from;       // voice | device | web | mcp | bobo | self
  uint16_t estimate = 0;  // minutes, 0 = unknown
  uint8_t postponed = 0;
  bool dueAllDay = false;  // the deadline is a day, not a time
  bool today = false;      // one of today's tasks (the cloud's list, or moved there on the device)
  bool open() const { return status == "todo" || status == "doing"; }
};

// The main loop and render() (changes take the render lock, so a page may read while it draws).
// The SD copy is read on first use.
bool tableValid();
// The planner day the table was taken on (YYYY-MM-DD).
std::string tableDay();
// Every item in the table, today's tasks first in the cloud's suggested order; `visit` returns false to stop.
void forEachItem(const std::function<bool(const Item&)>& visit);
bool findItem(const std::string& id, Item& out);
// Bumps on every change to the table (a tap, a sync result, a push from a voice chat).
uint32_t tableRevision();
// Bumps when a sync brought the cloud's table back.
uint32_t tableSyncs();

// A tap: changes the table now and queues the operation for the next sync.
// op: done, reopen, doing, today, tomorrow, someday, drop, step (with index), putDown, accept, dismiss.
void act(const std::string& id, const char* op, int index = -1);
// Operations not yet sent to the cloud.
size_t pendingOps();
// A row from another response (the Today overview, a calendar day) takes what is still queued for it:
// the response is older than those taps. False when nothing is queued for the row. `planned` gets the
// day a queued operation moved it to (empty when none did).
bool overlay(Row& row, std::string* planned = nullptr);
// A queued tick flips step `index` of the item (the cloud's page still shows it the old way).
bool stepToggled(const std::string& id, int index);
// The cloud refused a queued operation with a line to show (once).
std::string takeNotice();

// Rows the cloud changed during a voice chat (`bobo.planner.delta` "upsert"). Any task may call this.
void pushDelta(JsonArrayConst upsert);

// Asks for a sync at the next loop pass (a planner page opened).
void requestSync();
// Seconds since the cloud's table arrived; UINT32_MAX when it has not this boot.
uint32_t tableAge();
// Main loop, every pass: takes pushed rows, starts a due sync, takes its result.
void tableLoop();

// Epoch seconds: the system clock when it is set, else the table's clock plus the time since.
uint32_t clockNow();
// The planner day (YYYY-MM-DD) `days` after the one `at` falls in; a day starts at the cloud's day-start
// hour. Empty when `at` is no valid time and there is no table to take the day from.
std::string dayKeyAt(uint32_t at, int days = 0);
// ... after today.
std::string dayKey(int days = 0);

}  // namespace planner
