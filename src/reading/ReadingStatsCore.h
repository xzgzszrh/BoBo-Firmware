#pragma once

#include <cstddef>
#include <cstdint>

// Reading time of one BoBo account on this device: the part without Arduino or
// the SD card. src/reading/ReadingStats.cpp is the firmware glue (accounts, the
// file, the main-loop hooks, the cloud upload); test/reading_stats compiles
// this file as it is.
//
// What counts (ActivityClock): time runs only while book text is on screen in
// a reader (no reader menu or toolbar, no other page in front, never asleep),
// and each gap between two activity events (a page drawn, a key, a touch)
// contributes at most kGapCapMs. Nothing of 微信读书's own reading time is
// read or merged: this is the device's own count.
//
// Where it goes (Recorder): the seconds go to the open book at once and to the
// local day and hour they were read in. While the wall clock is not trusted
// yet they wait in Pending with their millis() and are filed, back-dated,
// once it is; what is still waiting at a sleep is kept in the file (held) and
// filed at the first trusted time after.
//
// The file (Store::encode / decode), little-endian:
//   header  kHeaderSize bytes:
//     0   char[4]  "BRST"
//     4   u16      kVersion
//     6   u16      days that follow
//     8   u16      books that follow
//     10  u16      longest streak seen (days)
//     12  u32      total seconds (lifetime, this account on this device)
//     16  u32      held seconds (read while the clock was not trusted)
//     20  u32      epoch of the last upload the cloud acknowledged, 0 = never
//     24  u8[8]    zero
//     32  char[64] account key ("id:<uuid>" or "user:<name>"), NUL padded
//     96  char[24] hardware id (bobo-<mac>), NUL padded
//     120 u8[8]    zero
//   days    kDayRecordSize each: i32 day, u32 seconds, u16 sessions, u16 0,
//           u32 rev, u32 syncedRev, u16 hours[24] (seconds per local hour)
//   books   kBookRecordSize each: char key[kKeyLen], char title[kTitleLen],
//           u32 seconds, u32 lastReadAt (epoch, 0 = not known), u32 rev,
//           u32 syncedRev
//   u32     CRC-32 (IEEE) of everything before it
namespace readingstats {

inline constexpr int kDays = 400;          // daily buckets: a ring by local day number
inline constexpr int kMaxBooks = 200;      // per-book totals: the least read one makes room
inline constexpr size_t kKeyLen = 40;      // "wr:<bookId>" / "lp:<16 hex>", NUL included
inline constexpr size_t kTitleLen = 64;    // UTF-8, NUL included, cut on a character boundary
inline constexpr size_t kAccountLen = 64;  // NUL included
inline constexpr size_t kHardwareLen = 24;
inline constexpr uint32_t kGapCapMs = 5UL * 60 * 1000;
inline constexpr uint32_t kStreakSeconds = 60;  // a day counts for streaks from one minute
inline constexpr uint32_t kDaySeconds = 24UL * 60 * 60;
inline constexpr int32_t kNoDay = INT32_MIN;
inline constexpr uint16_t kVersion = 1;
inline constexpr size_t kHeaderSize = 128;
inline constexpr size_t kDayRecordSize = 68;
inline constexpr size_t kBookRecordSize = kKeyLen + kTitleLen + 16;
inline constexpr size_t kMaxFileSize = kHeaderSize + kDays * kDayRecordSize + kMaxBooks * kBookRecordSize + 4;

// ---- calendar (proleptic Gregorian; day 0 = 1970-01-01, a Thursday) --------
int32_t daysFromCivil(int year, int month, int day);
void civilFromDays(int32_t days, int& year, int& month, int& day);
// 0 = Monday ... 6 = Sunday.
constexpr int weekdayMon0(const int32_t days) { return static_cast<int>(((days % 7) + 7 + 3) % 7); }

// ---- small helpers ----------------------------------------------------------
uint64_t fnv1a64(const char* text, uint64_t hash = 0xcbf29ce484222325ULL);
// Copies src into dst (cap bytes, NUL included), cut on a UTF-8 character boundary.
void copyUtf8(char* dst, size_t cap, const char* src);
uint32_t crc32(const uint8_t* data, size_t size, uint32_t crc = 0);

// ---- counting ---------------------------------------------------------------

// The main loop's samples to whole seconds read. now: millis(); visible: book
// text on screen; event: a page drawn, a key or a touch since the last sample.
// An interval counts when the text was visible at both of its ends, and only
// up to kGapCapMs after the last event (or after the text became visible).
class ActivityClock {
 public:
  uint32_t tick(uint32_t now, bool visible, bool event);
  void reset() { *this = ActivityClock{}; }

 private:
  uint32_t previous_ = 0, activeAt_ = 0, remainderMs_ = 0;
  bool visible_ = false;
};

// ---- storage ----------------------------------------------------------------

struct DayRecord {
  int32_t day = kNoDay;  // local day number; kNoDay = empty slot
  uint32_t seconds = 0;
  uint16_t sessions = 0;
  uint32_t rev = 0;        // bumped on every change
  uint32_t syncedRev = 0;  // the rev the cloud acknowledged
  uint16_t hours[24] = {};
  bool used() const { return day != kNoDay; }
  bool pending() const { return used() && rev != syncedRev; }
};

struct BookRecord {
  char key[kKeyLen] = {};
  char title[kTitleLen] = {};
  uint32_t seconds = 0;
  uint32_t lastReadAt = 0;
  uint32_t rev = 0, syncedRev = 0;
  bool used() const { return key[0] != 0; }
  bool pending() const { return used() && rev != syncedRev; }
};

struct ByteSink {
  virtual bool write(const uint8_t* data, size_t size) = 0;
};
struct ByteSource {
  virtual bool read(uint8_t* data, size_t size) = 0;
};

class Store {
 public:
  // An empty store for this account on this device.
  void reset(const char* account, const char* hardwareId);
  const char* account() const { return account_; }
  const char* hardwareId() const { return hardware_; }
  void setAccount(const char* account);

  // Seconds read on local `day` at local `hour` (0-23); newSession: the first
  // seconds of a reading session on that day. False (nothing filed) for a day
  // older than the window.
  bool addDay(int32_t day, int hour, uint32_t seconds, bool newSession);
  // The book's slot, added when new (the least read other book, preferably one
  // the cloud already has, makes room; `keep` is never dropped). -1 for an empty key.
  int book(const char* key, const char* title, int keep = -1);
  int findBook(const char* key) const;
  // Seconds read in book `index`; epoch: now, 0 while the clock is not trusted.
  void addBook(int index, uint32_t seconds, uint32_t epoch);
  void addTotal(uint32_t seconds) { total_ += seconds; }

  uint32_t held() const { return held_; }
  void setHeld(uint32_t seconds) { held_ = seconds; }
  uint32_t lastSyncAt() const { return lastSyncAt_; }
  void setLastSyncAt(uint32_t epoch) { lastSyncAt_ = epoch; }

  // Reads.
  const DayRecord* findDay(int32_t day) const;
  uint32_t daySeconds(int32_t day) const;
  uint32_t rangeSeconds(int32_t from, int32_t to) const;  // inclusive
  uint32_t totalSeconds() const { return total_; }
  // Days in a row with at least kStreakSeconds, ending today, or yesterday
  // while today has less (the streak is not broken before the day ends).
  int currentStreak(int32_t today) const;
  // The longest such run: the one remembered, or a longer one in the window.
  int bestStreak() const;
  const DayRecord& daySlot(int i) const { return days_[i]; }
  const BookRecord& bookSlot(int i) const { return books_[i]; }
  int bookCount() const;
  bool pending() const;  // anything the cloud has not acknowledged

  // Upload bookkeeping: the cloud has the record as it was at `rev`.
  void markDaySynced(int32_t day, uint32_t rev);
  void markBookSynced(const char* key, uint32_t rev);

  // The file. decode() leaves the store reset (and false) on any error.
  bool encode(ByteSink& out) const;
  bool decode(ByteSource& in);

 private:
  static int slot(int32_t day);
  int runEndingAt(int32_t day) const;
  DayRecord days_[kDays];
  BookRecord books_[kMaxBooks];
  char account_[kAccountLen] = {};
  char hardware_[kHardwareLen] = {};
  uint32_t total_ = 0, held_ = 0, lastSyncAt_ = 0;
  uint16_t best_ = 0;
};

// Seconds read while the wall clock is not trusted, with the millis() they
// were read at and the session they belong to.
class Pending {
 public:
  static constexpr int kSlots = 48;
  struct Slot {
    uint32_t atMs = 0;
    uint32_t seconds = 0;
    uint32_t session = 0;
  };
  // Seconds of `session` read at nowMs. A slot covers up to five minutes of
  // one session (filed at its start); when all are taken the last one grows.
  void add(uint32_t nowMs, uint32_t seconds, uint32_t session);
  bool empty() const { return count_ == 0; }
  uint32_t total() const;
  int count() const { return count_; }
  const Slot& at(int i) const { return slots_[i]; }
  void clear() { count_ = 0; }

 private:
  Slot slots_[kSlots];
  int count_ = 0;
};

// The local day number and hour of an epoch in the device's timezone.
using LocalTimeFn = bool (*)(uint32_t epoch, int32_t& day, int& hour);

// Files counted seconds: to the book at once, to the day and hour when the
// clock is trusted, else into Pending until it is. Sessions count once per
// local day they file into.
class Recorder {
 public:
  // A book was opened: a new reading session.
  void openSession() { ++session_; }
  // seconds just read (ActivityClock) in book slot `book` (-1: none). epoch:
  // now, 0 while not trusted. Returns true when the store changed.
  bool credit(Store& store, int book, uint32_t seconds, uint32_t nowMs, uint32_t epoch, LocalTimeFn local);
  // The clock became trusted (or still is): files what Pending holds,
  // back-dated by millis(), and the store's held seconds at now. True when
  // the store changed.
  bool settle(Store& store, uint32_t nowMs, uint32_t epoch, LocalTimeFn local);
  // Going to sleep (or switching accounts): Pending's seconds become the
  // store's held seconds (filed at the next trusted time).
  void park(Store& store);
  const Pending& pending() const { return pending_; }

 private:
  bool file(Store& store, uint32_t epoch, uint32_t seconds, uint32_t session, LocalTimeFn local);
  Pending pending_;
  uint32_t session_ = 1;
  uint32_t filedSession_ = 0;
  int32_t filedDay_ = kNoDay;
};

}  // namespace readingstats
