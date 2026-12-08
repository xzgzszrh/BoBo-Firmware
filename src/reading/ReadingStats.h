#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "ReadingStatsCore.h"

// 阅读统计: reading time of the signed-in BoBo account on this device, kept
// per account in sdpaths::kStatsDir and uploaded to BoBo Cloud per (account,
// device). Counting rules and the file format: ReadingStatsCore.h. Nothing is
// counted while no BoBo account is signed in, and 微信读书's own reading time
// is never read or merged: 微信读书 books read in this reader count like any
// other book, under their bookId.
//
// Writes: at most once a minute while reading, when the reader closes and
// before sleep (temp file + rename). Upload: POST /api/device/v1/reading-stats
// (bobocloud::readingStatsUpload) in the background network window, the days
// and books changed since the last acknowledged upload, as absolute values.
//
// Every call is on the main task unless noted; the upload runs on its own task
// and only takes the internal mutex briefly.
namespace readingstats {

// ---- reader hooks -----------------------------------------------------------

// "lp:<16 hex>": the key of a book on the card (a hash of its path).
std::string bookKeyForPath(const std::string& path);
// "wr:<bookId>": a 微信读书 book.
std::string bookKeyForWeRead(const char* bookId);
// API 8 "reading.stats": "app:<appid>:<key>", or "app:#<16 hex>:<16 hex>" (hashes of both) when
// that does not fit a record's key (kKeyLen).
std::string bookKeyForApp(const std::string& appId, const std::string& key);
// The app id behind a key bookKeyForApp made, matched against `ids` (installed apps); "" if none.
std::string appOfBookKey(const char* key, const std::string* ids, size_t count);
// A reader shows a book. Readers may stack (a book opened from a book);
// closeBook() with the same key ends this one.
void openBook(const char* key, const char* title);
// A page was drawn: an activity event. Any task (the reader's render task).
void notePage();
// The reader closed: what it read is filed and the file written.
void closeBook(const char* key);

// ---- main loop --------------------------------------------------------------

// Every pass: visible = book text on screen (ActivityManager::isReadingTextVisible),
// input = a key or a touch this pass. Also starts the upload when it is due.
void tick(bool visible, bool input);
// Deep sleep is next: files what can be filed, keeps the rest, writes the file.
void beforeSleep();

// ---- cloud ------------------------------------------------------------------

// A check-in succeeded (BoBoCloud; its network window is open): upload what
// the cloud does not have yet. Any task.
void onCheckin();
// An upload is running.
bool syncing();

// ---- what the pages show ----------------------------------------------------

// Today's local day number, kNoDay while the clock is not trusted.
int32_t today();
// Seconds read on a local day (0 outside the window or while signed out).
uint32_t daySeconds(int32_t day);
// UI/main, read-only: resolveAccount may not yet have switched stores. Return
// false (out = 0) unless the loaded, readable store belongs to this owner id.
bool daySecondsForOwner(const std::string& ownerId, int32_t day, uint32_t& out);
// Pet evolution summary: the same, plus the seconds read 22:00-05:00 local that day.
bool dayProfileForOwner(const std::string& ownerId, int32_t day, uint32_t& seconds, uint32_t& nightSeconds);

struct Summary {
  bool signedIn = false;    // an account is signed in: reading counts
  bool clockValid = false;  // the wall clock is trusted, so days are known
  uint32_t today = 0;       // seconds
  uint32_t week = 0;        // Monday to today
  uint32_t total = 0;       // lifetime, this account on this device
  int streak = 0;           // days in a row with a minute or more
  int bestStreak = 0;
};
Summary summary();

inline constexpr int kChartDays = 30;
inline constexpr int kTopBooks = 50;
struct BookRow {
  char key[kKeyLen] = {};  // "lp:..." / "wr:..." / "app:..." (an app's book, API 8)
  char title[kTitleLen] = {};
  uint32_t seconds = 0;
  uint32_t lastReadAt = 0;
};
struct Detail : Summary {
  int32_t todayDay = kNoDay;
  uint32_t days[kChartDays] = {};  // seconds; days[kChartDays - 1] is today
  uint32_t hours[24] = {};         // seconds per local hour over those days
  int activeDays = 0;              // of those days, the ones with a minute or more
  uint32_t lastSyncAt = 0;         // epoch of the last acknowledged upload, 0 = never
  bool syncPending = false;        // something the cloud does not have yet
  int bookCount = 0;               // books with reading time (books[] holds the first kTopBooks)
  BookRow books[kTopBooks];        // most read first
};
// Fills out; false (out = signed-out defaults) while no account is signed in.
bool detail(Detail& out);

// A2 (S7 Agent): what the reading-habit projection is computed from
// (src/agent/AgentCore.h). Aggregates only: no book is read. Main task.
struct HabitWindow {
  std::string account;      // the loaded stats' account key ("id:<uuid>"), "" for none
  bool readable = false;    // loaded and not blocked by an unreadable file
  bool clockValid = false;
  int32_t today = kNoDay;
  uint32_t todaySeconds = 0, weekSeconds = 0;
  int streak = 0;
  int32_t oldestDay = kNoDay;  // the oldest local day with reading time
  int activeDays = 0;          // of the last windowDays, the ones with a minute or more
  uint32_t hours[24] = {};     // seconds per local hour over those days
  uint32_t windowSeconds = 0;  // all seconds over those days
};
// windowDays: the days ending today the window covers (1..kDays; the projection uses
// kChartDays, the pet's level-up summary 14).
void habitWindow(HabitWindow& out, int windowDays = kChartDays);

// "45 分钟", "3.5 小时", "126 小时": minutes under an hour, then hours with one
// decimal under ten.
std::string durationShort(uint32_t seconds);
// "45 分钟", "3 小时 20 分".
std::string durationLong(uint32_t seconds);

}  // namespace readingstats
