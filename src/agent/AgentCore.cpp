#include "AgentCore.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "reading/ReadingStatsCore.h"

namespace agent {
namespace {

constexpr uint32_t kMaxTodayMinutes = 24 * 60;
constexpr uint32_t kMaxWeekMinutes = 7 * 24 * 60;
constexpr uint32_t kMaxStreak = 4000;
constexpr uint32_t kMaxVersion = 0x7fffffffU;
constexpr const char* kMagic = "BAGC 1";

constexpr const char* kPurposeTokens[kPurposes] = {"reading_habits", "memory"};

// Local hours to periods: night 22-4, morning 5-10, afternoon 11-16, evening 17-21.
Period periodOfHour(const int hour) {
  if (hour >= 5 && hour <= 10) return Period::Morning;
  if (hour >= 11 && hour <= 16) return Period::Afternoon;
  if (hour >= 17 && hour <= 21) return Period::Evening;
  return Period::Night;
}

bool hexDigit(const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }

// Appends printf output at *len; false (nothing more) when it would not fit.
__attribute__((format(printf, 4, 5))) bool put(char* out, const size_t cap, size_t& len, const char* fmt, ...) {
  if (len >= cap) return false;
  va_list args;
  va_start(args, fmt);
  const int n = vsnprintf(out + len, cap - len, fmt, args);
  va_end(args);
  if (n < 0 || static_cast<size_t>(n) >= cap - len) return false;
  len += static_cast<size_t>(n);
  return true;
}

// Splits a line into at most `max` space separated fields (in place).
int fields(char* line, char** out, const int max) {
  int n = 0;
  for (char* p = line; *p;) {
    while (*p == ' ') *p++ = 0;
    if (!*p) break;
    if (n == max) return max + 1;
    out[n++] = p;
    while (*p && *p != ' ') ++p;
  }
  return n;
}

bool parseU32(const char* text, uint32_t& out, const uint32_t max) {
  if (!text || !*text || strlen(text) > 10) return false;
  uint64_t v = 0;
  for (const char* p = text; *p; ++p) {
    if (*p < '0' || *p > '9') return false;
    v = v * 10 + static_cast<uint64_t>(*p - '0');
  }
  if (v > max) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

bool parseFlag(const char* text, bool& out) {
  if (!text || (strcmp(text, "0") != 0 && strcmp(text, "1") != 0)) return false;
  out = text[0] == '1';
  return true;
}

}  // namespace

// ---- reading-habit projection -------------------------------------------------

const char* periodToken(const Period period) {
  switch (period) {
    case Period::Morning:
      return "morning";
    case Period::Afternoon:
      return "afternoon";
    case Period::Evening:
      return "evening";
    case Period::Night:
      return "night";
    default:
      return nullptr;
  }
}

Period usualPeriod(const uint32_t hours[24], const int activeDays, const int32_t oldestDay, const int32_t today) {
  if (today == kNoDay || oldestDay == kNoDay || oldestDay > today) return Period::None;
  // The 30-day window must lie wholly inside this account's history on the device.
  if (today - oldestDay < kPeriodWindowDays - 1) return Period::None;
  if (activeDays < kPeriodMinActiveDays) return Period::None;
  uint64_t bucket[5] = {};
  uint64_t total = 0;
  for (int h = 0; h < 24; ++h) {
    bucket[static_cast<int>(periodOfHour(h))] += hours[h];
    total += hours[h];
  }
  if (total < kPeriodMinSeconds) return Period::None;
  int top = 1;
  for (int p = 2; p <= 4; ++p)
    if (bucket[p] > bucket[top]) top = p;
  uint64_t second = 0;
  for (int p = 1; p <= 4; ++p)
    if (p != top && bucket[p] > second) second = bucket[p];
  // A clear habit: at least half of the time, and half again as much as the runner-up.
  if (bucket[top] * 2 < total || bucket[top] * 2 < second * 3) return Period::None;
  return static_cast<Period>(top);
}

int nightPercent(const uint32_t hours[24]) {
  uint64_t night = 0, total = 0;
  for (int h = 0; h < 24; ++h) {
    total += hours[h];
    if (h >= 22 || h < 5) night += hours[h];
  }
  return total ? static_cast<int>(night * 100 / total) : 0;
}

Omit projectHabit(const HabitInputs& in, const int32_t today, Habit& out) {
  out = Habit{};
  if (!in.ownerTrusted) return Omit::NoOwner;
  if (!in.statsReadable) return Omit::Unreadable;
  if (!in.clockValid || today == kNoDay || in.asOfDay == kNoDay) return Omit::NoClock;
  if (in.asOfDay != today) return Omit::Stale;
  const uint32_t todayMinutes = in.todaySeconds / 60;
  const uint32_t weekMinutes = in.weekSeconds / 60;
  if (todayMinutes > kMaxTodayMinutes || weekMinutes > kMaxWeekMinutes || weekMinutes < todayMinutes ||
      in.streakDays < 0 || static_cast<uint32_t>(in.streakDays) > kMaxStreak)
    return Omit::Implausible;
  out.asOfDay = in.asOfDay;
  out.todayMinutes = todayMinutes;
  out.weekMinutes = weekMinutes;
  out.streakDays = static_cast<uint32_t>(in.streakDays);
  out.period = usualPeriod(in.hours, in.activeDays, in.oldestDay, today);
  return Omit::None;
}

size_t encodeHabit(const Habit& habit, char* out, const size_t cap) {
  if (!out || cap == 0 || habit.asOfDay == kNoDay) return 0;
  int y = 0, m = 0, d = 0;
  readingstats::civilFromDays(habit.asOfDay, y, m, d);
  if (y < 2000 || y > 9999) {
    out[0] = 0;
    return 0;
  }
  size_t len = 0;
  bool ok = put(out, cap, len,
                "{\"schema\":1,\"asOfLocalDay\":\"%04d-%02d-%02d\",\"todayMinutes\":%lu,\"weekMinutes\":%lu,"
                "\"streakDays\":%lu",
                y, m, d, static_cast<unsigned long>(habit.todayMinutes), static_cast<unsigned long>(habit.weekMinutes),
                static_cast<unsigned long>(habit.streakDays));
  if (ok && periodToken(habit.period)) ok = put(out, cap, len, ",\"usualPeriod\":\"%s\"", periodToken(habit.period));
  ok = ok && put(out, cap, len, "}");
  if (!ok || len > kHabitMaxBytes) {
    out[0] = 0;
    return 0;
  }
  return len;
}

// ---- consent ----------------------------------------------------------------------

const char* purposeToken(const Purpose purpose) {
  const int i = static_cast<int>(purpose);
  return i >= 0 && i < kPurposes ? kPurposeTokens[i] : "";
}

bool purposeFromToken(const std::string_view token, Purpose& out) {
  for (int i = 0; i < kPurposes; ++i) {
    if (token == kPurposeTokens[i]) {
      out = static_cast<Purpose>(i);
      return true;
    }
  }
  return false;
}

bool outcomeFromToken(const std::string_view token, Outcome& out) {
  if (token == "applied") {
    out = Outcome::Applied;
  } else if (token == "noop") {
    out = Outcome::Noop;
  } else if (token == "rejected") {
    out = Outcome::Rejected;
  } else {
    out = Outcome::Unknown;
    return false;
  }
  return true;
}

bool isUuid(const std::string_view text) {
  if (text.size() != kUuidLen) return false;
  for (size_t i = 0; i < kUuidLen; ++i) {
    const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
    if (dash ? text[i] != '-' : !hexDigit(text[i])) return false;
  }
  return true;
}

void uuidV4(const uint8_t random[16], char* out) {
  uint8_t b[16];
  memcpy(b, random, sizeof(b));
  b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);
  b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);
  static const char kHex[] = "0123456789abcdef";
  size_t o = 0;
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) out[o++] = '-';
    out[o++] = kHex[b[i] >> 4];
    out[o++] = kHex[b[i] & 0x0F];
  }
  out[o] = 0;
}

void ConsentBook::reset(const char* owner) {
  *this = ConsentBook{};
  if (owner && isUuid(owner)) memcpy(owner_, owner, kUuidLen + 1);
}

bool ConsentBook::set(const Purpose p, const bool granted, const RandomFn random) {
  const int i = static_cast<int>(p);
  if (i < 0 || i >= kPurposes || !owner_[0] || !random) return false;
  ConsentEntry& e = entries_[i];
  if (e.effective() == granted) return false;
  uint8_t bytes[16];
  random(bytes, sizeof(bytes));
  PendingOp op;
  uuidV4(bytes, op.id);
  op.granted = granted;
  op.base = e.version;
  e.op = op;
  return true;
}

bool ConsentBook::clear(const RandomFn random) {
  bool changed = false;
  for (int i = 0; i < kPurposes; ++i) {
    changed |= set(static_cast<Purpose>(i), false, random);
    if (entries_[i].asked) {
      entries_[i].asked = false;
      changed = true;
    }
  }
  return changed;
}

void ConsentBook::markAsked(const Purpose p) {
  const int i = static_cast<int>(p);
  if (i >= 0 && i < kPurposes) entries_[i].asked = true;
}

bool ConsentBook::apply(const ServerState* states, const size_t stateCount, const OpResult* results,
                        const size_t resultCount) {
  bool changed = false;
  for (size_t r = 0; r < resultCount; ++r) {
    if (!isUuid(results[r].id) || results[r].outcome == Outcome::Unknown) continue;
    for (auto& e : entries_) {
      if (e.op.used() && strcmp(e.op.id, results[r].id) == 0) {
        e.op = PendingOp{};
        changed = true;
      }
    }
  }
  for (size_t s = 0; s < stateCount; ++s) {
    const int i = static_cast<int>(states[s].purpose);
    if (i < 0 || i >= kPurposes || states[s].version > kMaxVersion) continue;
    ConsentEntry& e = entries_[i];
    if (e.granted != states[s].granted || e.version != states[s].version) {
      e.granted = states[s].granted;
      e.version = states[s].version;
      changed = true;
    }
  }
  return changed;
}

size_t ConsentBook::encode(char* out, const size_t cap) const {
  if (!out || cap == 0) return 0;
  size_t len = 0;
  bool ok = put(out, cap, len, "%s\nowner %s\n", kMagic, owner_[0] ? owner_ : "-");
  for (int i = 0; ok && i < kPurposes; ++i) {
    const ConsentEntry& e = entries_[i];
    ok = put(out, cap, len, "%s %d %lu %d %s %d %lu\n", kPurposeTokens[i], e.granted ? 1 : 0,
             static_cast<unsigned long>(e.version), e.asked ? 1 : 0, e.op.used() ? e.op.id : "-", e.op.granted ? 1 : 0,
             static_cast<unsigned long>(e.op.base));
  }
  const uint32_t crc = ok ? readingstats::crc32(reinterpret_cast<const uint8_t*>(out), len) : 0;
  ok = ok && put(out, cap, len, "crc %08lx\n", static_cast<unsigned long>(crc));
  if (!ok) {
    out[0] = 0;
    return 0;
  }
  return len;
}

bool ConsentBook::decode(const char* text, const size_t len) {
  reset("");
  if (!text || len == 0 || len >= kMaxFileBytes) return false;
  char buf[kMaxFileBytes];
  memcpy(buf, text, len);
  buf[len] = 0;
  if (strlen(buf) != len) return false;  // an embedded NUL
  // The CRC line is the last one and covers everything before it.
  char* crcLine = nullptr;
  for (char* p = strstr(buf, "\ncrc "); p; p = strstr(p + 1, "\ncrc ")) crcLine = p + 1;
  if (!crcLine) return false;
  uint32_t want = 0;
  {
    char* end = nullptr;
    const char* hex = crcLine + 4;
    if (strlen(hex) != 9 || hex[8] != '\n') return false;
    for (int k = 0; k < 8; ++k)
      if (!hexDigit(hex[k])) return false;
    want = static_cast<uint32_t>(strtoul(hex, &end, 16));
    if (end != hex + 8) return false;
  }
  const size_t body = static_cast<size_t>(crcLine - buf);
  if (readingstats::crc32(reinterpret_cast<const uint8_t*>(buf), body) != want) return false;
  *crcLine = 0;

  ConsentBook book;
  int line = 0;
  bool seen[kPurposes] = {};
  for (char* p = buf; *p;) {
    char* end = strchr(p, '\n');
    if (!end) return false;
    *end = 0;
    char* f[8];
    const int n = fields(p, f, 7);
    if (line == 0) {
      if (strcmp(p, "BAGC") != 0 || n != 2 || strcmp(f[1], "1") != 0) return false;
    } else if (line == 1) {
      if (n != 2 || strcmp(f[0], "owner") != 0) return false;
      if (strcmp(f[1], "-") != 0) {
        if (!isUuid(f[1])) return false;
        memcpy(book.owner_, f[1], kUuidLen + 1);
      }
    } else {
      Purpose purpose;
      if (n != 7) return false;
      if (purposeFromToken(f[0], purpose)) {  // a purpose of a later firmware is skipped
        const int i = static_cast<int>(purpose);
        if (seen[i]) return false;
        seen[i] = true;
        ConsentEntry e;
        if (!parseFlag(f[1], e.granted) || !parseU32(f[2], e.version, kMaxVersion) || !parseFlag(f[3], e.asked) ||
            !parseFlag(f[5], e.op.granted) || !parseU32(f[6], e.op.base, kMaxVersion))
          return false;
        if (strcmp(f[4], "-") != 0) {
          if (!isUuid(f[4])) return false;
          memcpy(e.op.id, f[4], kUuidLen + 1);
        } else {
          e.op = PendingOp{};
        }
        book.entries_[i] = e;
      }
    }
    ++line;
    p = end + 1;
  }
  if (line < 2) return false;
  *this = book;
  return true;
}

}  // namespace agent
