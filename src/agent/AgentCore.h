#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// A2 (S7 Agent): the parts of "what BoBo may know about the reader" that have
// neither Arduino, ESP-IDF nor the SD card in them; src/agent/AgentContext.cpp
// is the firmware glue, test/agent_core_test.cpp compiles this file as it is.
//
//
// 1. The reading-habit projection v1. A few aggregate numbers computed on the
//    device from readingstats and handed to one recipient (the BoBo realtime
//    conversation) when the account allowed it:
//      {"schema":1,"asOfLocalDay":"2026-11-21","todayMinutes":12,"weekMinutes":85,
//       "streakDays":3[,"usualPeriod":"evening"]}
//    Seconds round down to minutes; the week starts on the local Monday. No
//    titles, book ids, paths, pages, text, per-page times or conversations,
//    ever. Omitted (never zeros dressed up as an observation) without a
//    trusted owner or clock, for data of another day, or when it would not
//    fit kHabitMaxBytes. "usualPeriod" only from at least 30 local days of
//    history with enough reading in it and a clear winner; ties and thin
//    samples say nothing.
// 2. Consent per account, recipient and purpose ("允许 BoBo 使用阅读习惯"),
//    kept on the device as a small book per owner, with at most one pending
//    operation per purpose (an idempotent id that rides the next BoBo session
//    start to the account; the server applies "off" always and "on" only on
//    top of the version the device last saw). Default: off, never asked.
namespace agent {

inline constexpr int32_t kNoDay = INT32_MIN;
inline constexpr size_t kHabitMaxBytes = 256;  // UTF-8 bytes of the JSON, the plan's cap
inline constexpr int kPeriodWindowDays = 30;
inline constexpr int kPeriodMinActiveDays = 8;
inline constexpr uint32_t kPeriodMinSeconds = 3UL * 60 * 60;

// ---- reading-habit projection ----------------------------------------------

enum class Period : uint8_t { None, Morning, Afternoon, Evening, Night };
// "morning" ... ; nullptr for None.
const char* periodToken(Period period);

// What readingstats knows, read once on the main task (src/agent/AgentContext.cpp).
struct HabitInputs {
  bool ownerTrusted = false;  // a confirmed BoBo account id (UUID), and the stats are that account's
  bool statsReadable = true;  // the stats file loaded (an unreadable one counts nothing)
  bool clockValid = false;    // the wall clock is trusted
  int32_t asOfDay = kNoDay;   // the local day these numbers were read on
  uint32_t todaySeconds = 0;
  uint32_t weekSeconds = 0;  // local Monday to asOfDay
  int streakDays = 0;
  // For usualPeriod: the oldest local day with any reading of this account on
  // this device, the days of the last kPeriodWindowDays with a minute or more,
  // and the seconds per local hour over those days.
  int32_t oldestDay = kNoDay;
  int activeDays = 0;
  uint32_t hours[24] = {};
};

enum class Omit : uint8_t {
  None,         // a projection
  NoOwner,      // signed out, owner not confirmed, or the stats belong to someone else
  Unreadable,   // the stats file could not be read
  NoClock,      // no trusted wall clock
  Stale,        // computed for another local day than today
  Implausible,  // numbers out of range (a damaged file): nothing rather than garbage
};

struct Habit {
  int32_t asOfDay = kNoDay;
  uint32_t todayMinutes = 0;
  uint32_t weekMinutes = 0;
  uint32_t streakDays = 0;
  Period period = Period::None;
};

// `today`: the local day number now (kNoDay without a trusted clock).
Omit projectHabit(const HabitInputs& in, int32_t today, Habit& out);
// The coarse usual reading period, or None (see the header comment).
Period usualPeriod(const uint32_t hours[24], int activeDays, int32_t oldestDay, int32_t today);
// The share (0-100, rounded down) of `hours` read 22:00-05:00, the pet level-up
// summary's nightPercent; 0 for no reading.
int nightPercent(const uint32_t hours[24]);
// The JSON above into out (NUL terminated). Returns its length, 0 when it does
// not fit `cap` or kHabitMaxBytes.
size_t encodeHabit(const Habit& habit, char* out, size_t cap);

// ---- consent ------------------------------------------------------------------

// The one recipient this firmware hands context to. XiaoZhi has no
// controllable context slot (its server owns the role prompt), so it gets none.
inline constexpr const char* kRecipient = "bobo.realtime";
enum class Purpose : uint8_t { ReadingHabits = 0, Memory = 1, Count = 2 };
inline constexpr int kPurposes = static_cast<int>(Purpose::Count);
const char* purposeToken(Purpose purpose);  // "reading_habits", "memory"
bool purposeFromToken(std::string_view token, Purpose& out);

inline constexpr size_t kUuidLen = 36;
bool isUuid(std::string_view text);  // canonical lowercase 8-4-4-4-12
// A version-4 UUID from 16 random bytes into out[kUuidLen + 1].
void uuidV4(const uint8_t random[16], char* out);
using RandomFn = void (*)(uint8_t* out, size_t size);

struct PendingOp {
  char id[kUuidLen + 1] = {};  // empty: none
  bool granted = false;
  uint32_t base = 0;  // the server version the change was made on
  bool used() const { return id[0] != 0; }
};

struct ConsentEntry {
  bool granted = false;   // the account's state as last heard from the server
  uint32_t version = 0;   // its server version, 0 = never set
  bool asked = false;     // the one-time question was answered on this device
  PendingOp op;           // a local change the server has not acknowledged yet
  // What the device acts on: the local change while one is pending.
  bool effective() const { return op.used() ? op.granted : granted; }
};

enum class Outcome : uint8_t { Applied, Noop, Rejected, Unknown };
bool outcomeFromToken(std::string_view token, Outcome& out);

struct ServerState {
  Purpose purpose = Purpose::ReadingHabits;
  bool granted = false;
  uint32_t version = 0;
};
struct OpResult {
  char id[kUuidLen + 1] = {};
  Outcome outcome = Outcome::Unknown;
};

class ConsentBook {
 public:
  static constexpr size_t kMaxFileBytes = 512;

  // An empty book (everything off, never asked) for this owner; "" for none.
  void reset(const char* owner);
  const char* owner() const { return owner_; }
  const ConsentEntry& entry(Purpose p) const { return entries_[static_cast<int>(p)]; }

  // A change by the user on this device: a new pending op (a new id; the old
  // pending one, sent or not, is superseded). False when nothing changes.
  bool set(Purpose p, bool granted, RandomFn random);
  // Turns every purpose off (pending ops) and forgets the one-time answers.
  bool clear(RandomFn random);
  void markAsked(Purpose p);

  // The server's answer for kRecipient: outcomes first (their ops stop being
  // pending), then the states (the base the remaining ops overlay). True when
  // the book changed.
  bool apply(const ServerState* states, size_t stateCount, const OpResult* results, size_t resultCount);

  // The file: a few text lines and a CRC-32. encode() returns the length (0:
  // does not fit); decode() leaves the book reset (and false) on any error.
  size_t encode(char* out, size_t cap) const;
  bool decode(const char* text, size_t len);

 private:
  char owner_[kUuidLen + 1] = {};
  ConsentEntry entries_[kPurposes];
};

}  // namespace agent
