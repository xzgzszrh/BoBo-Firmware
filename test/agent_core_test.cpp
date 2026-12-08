// Host test of src/agent/AgentCore.cpp (A2): the reading-habit projection v1 and
// the per-owner consent book. Run: python3 test/test_agent_core.py
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#include "agent/AgentCore.h"
#include "reading/ReadingStatsCore.h"

using namespace agent;

namespace {
int failures = 0;
#define CHECK(cond)                                                \
  do {                                                             \
    if (!(cond)) {                                                 \
      std::fprintf(stderr, "%s:%d: CHECK(%s)\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                  \
    }                                                              \
  } while (0)

const int32_t kToday = readingstats::daysFromCivil(2026, 11, 21);  // a Saturday
const char* kOwner = "11111111-1111-4111-8111-111111111111";
const char* kOther = "22222222-2222-4222-8222-222222222222";

uint8_t counter = 0;
void fakeRandom(uint8_t* out, size_t n) {
  for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(++counter * 37 + i);
}

HabitInputs trusted() {
  HabitInputs in;
  in.ownerTrusted = true;
  in.clockValid = true;
  in.asOfDay = kToday;
  in.todaySeconds = 12 * 60 + 59;  // 12 min 59 s -> 12
  in.weekSeconds = 85 * 60 + 30;
  in.streakDays = 3;
  return in;
}

void projection() {
  Habit h;
  char json[300];
  // The plain v1 projection; seconds round down.
  CHECK(projectHabit(trusted(), kToday, h) == Omit::None);
  CHECK(h.todayMinutes == 12 && h.weekMinutes == 85 && h.streakDays == 3 && h.period == Period::None);
  const size_t n = encodeHabit(h, json, sizeof(json));
  CHECK(n > 0 && n <= kHabitMaxBytes);
  CHECK(std::string(json) ==
        R"({"schema":1,"asOfLocalDay":"2026-11-21","todayMinutes":12,"weekMinutes":85,"streakDays":3})");
  // No ids, titles, paths or pages can appear: the encoder has no such fields.
  CHECK(!strstr(json, "title") && !strstr(json, "book") && !strstr(json, "/"));

  // Omitted, never zeros: no owner, unreadable, no clock, stale, damaged.
  HabitInputs in = trusted();
  in.ownerTrusted = false;
  CHECK(projectHabit(in, kToday, h) == Omit::NoOwner && h.asOfDay == kNoDay);
  in = trusted();
  in.statsReadable = false;
  CHECK(projectHabit(in, kToday, h) == Omit::Unreadable);
  in = trusted();
  in.clockValid = false;
  CHECK(projectHabit(in, kToday, h) == Omit::NoClock);
  CHECK(projectHabit(trusted(), kNoDay, h) == Omit::NoClock);
  in = trusted();
  in.asOfDay = kToday - 1;  // read yesterday: more than a local day old today
  CHECK(projectHabit(in, kToday, h) == Omit::Stale);
  in = trusted();
  in.todaySeconds = 25 * 3600;
  CHECK(projectHabit(in, kToday, h) == Omit::Implausible);
  in = trusted();
  in.weekSeconds = 60;  // less than today
  CHECK(projectHabit(in, kToday, h) == Omit::Implausible);
  in = trusted();
  in.streakDays = -1;
  CHECK(projectHabit(in, kToday, h) == Omit::Implausible);
  CHECK(encodeHabit(Habit{}, json, sizeof(json)) == 0);
  // A buffer too small gives nothing, not a cut JSON.
  CHECK(projectHabit(trusted(), kToday, h) == Omit::None);
  CHECK(encodeHabit(h, json, 40) == 0 && json[0] == 0);

  // A real zero day with a trusted clock and owner is an observation.
  in = trusted();
  in.todaySeconds = 59;
  in.weekSeconds = 59;
  in.streakDays = 0;
  CHECK(projectHabit(in, kToday, h) == Omit::None && h.todayMinutes == 0);

  // The largest projection still fits the cap.
  in = trusted();
  in.todaySeconds = 24 * 3600;
  in.weekSeconds = 7 * 24 * 3600;
  in.streakDays = 4000;
  in.oldestDay = kToday - 400;
  in.activeDays = 30;
  in.hours[23] = 100 * 3600;
  CHECK(projectHabit(in, kToday, h) == Omit::None && h.period == Period::Night);
  CHECK(encodeHabit(h, json, sizeof(json)) > 0 && strlen(json) <= kHabitMaxBytes);
  CHECK(strstr(json, "\"usualPeriod\":\"night\"") != nullptr);
}

void period() {
  uint32_t hours[24] = {};
  for (int h = 19; h <= 21; ++h) hours[h] = 3600;  // 3 h in the evening
  hours[8] = 1200;
  const int32_t old = kToday - 40;
  CHECK(usualPeriod(hours, 12, old, kToday) == Period::Evening);
  // Less than 30 days of history on this device: nothing.
  CHECK(usualPeriod(hours, 12, kToday - 28, kToday) == Period::None);
  CHECK(usualPeriod(hours, 12, kToday - 29, kToday) == Period::Evening);  // exactly 30 local days
  CHECK(usualPeriod(hours, 12, kNoDay, kToday) == Period::None);
  // Too few reading days, too little time.
  CHECK(usualPeriod(hours, kPeriodMinActiveDays - 1, old, kToday) == Period::None);
  uint32_t thin[24] = {};
  thin[20] = 3600;
  CHECK(usualPeriod(thin, 12, old, kToday) == Period::None);
  // A tie or a close runner-up is not a habit.
  uint32_t tie[24] = {};
  tie[8] = tie[9] = 3600;     // morning 2 h
  tie[20] = tie[21] = 3600;   // evening 2 h
  CHECK(usualPeriod(tie, 12, old, kToday) == Period::None);
  uint32_t close[24] = {};
  close[20] = 3 * 3600;  // evening 3 h
  close[13] = 2 * 3600 + 1800;  // afternoon 2.5 h: 3 < 1.5 * 2.5
  CHECK(usualPeriod(close, 12, old, kToday) == Period::None);
  // Night wraps midnight.
  uint32_t night[24] = {};
  night[23] = night[0] = night[1] = 3600;
  CHECK(usualPeriod(night, 12, old, kToday) == Period::Night);
  CHECK(std::string(periodToken(Period::Morning)) == "morning" && periodToken(Period::None) == nullptr);
  // The pet summary's night share: 22:00-05:00.
  uint32_t mixed[24] = {};
  mixed[22] = mixed[4] = 1800;  // night 1 h
  mixed[5] = mixed[21] = 1800;  // day 1 h
  CHECK(nightPercent(mixed) == 50);
  uint32_t none[24] = {};
  CHECK(nightPercent(none) == 0);
  mixed[5] = 0;
  CHECK(nightPercent(mixed) == 66);
}

void consent() {
  ConsentBook book;
  book.reset(kOwner);
  // Default: off, never asked, nothing pending.
  for (int i = 0; i < kPurposes; ++i) {
    const auto& e = book.entry(static_cast<Purpose>(i));
    CHECK(!e.effective() && !e.asked && !e.op.used() && e.version == 0);
  }
  // No owner: no change possible.
  ConsentBook nobody;
  nobody.reset("not-a-uuid");
  CHECK(nobody.owner()[0] == 0 && !nobody.set(Purpose::ReadingHabits, true, fakeRandom));

  CHECK(book.set(Purpose::ReadingHabits, true, fakeRandom));
  const auto& rh = book.entry(Purpose::ReadingHabits);
  CHECK(rh.effective() && !rh.granted && rh.op.used() && rh.op.granted && rh.op.base == 0 && isUuid(rh.op.id));
  CHECK(rh.op.id[14] == '4');  // version 4
  CHECK(!book.set(Purpose::ReadingHabits, true, fakeRandom));  // same value: no new op
  char first[kUuidLen + 1];
  memcpy(first, rh.op.id, sizeof(first));
  // Turned off again before it was sent: a new op supersedes it (the old one may be in flight).
  CHECK(book.set(Purpose::ReadingHabits, false, fakeRandom));
  CHECK(!rh.effective() && rh.op.used() && !rh.op.granted && strcmp(rh.op.id, first) != 0);
  CHECK(book.set(Purpose::ReadingHabits, true, fakeRandom));

  // The server applied it: version 1, nothing pending.
  OpResult res;
  memcpy(res.id, rh.op.id, sizeof(res.id));
  res.outcome = Outcome::Applied;
  ServerState st{Purpose::ReadingHabits, true, 1};
  CHECK(book.apply(&st, 1, &res, 1));
  CHECK(rh.granted && rh.version == 1 && !rh.op.used() && rh.effective());

  // The portal turned it off (version 2), heard with the next session: the device follows.
  ServerState off{Purpose::ReadingHabits, false, 2};
  CHECK(book.apply(&off, 1, nullptr, 0));
  CHECK(!rh.effective() && rh.version == 2);

  // A grant on a stale base is rejected by the server: the device shows off.
  CHECK(book.set(Purpose::ReadingHabits, true, fakeRandom));
  CHECK(rh.op.base == 2);
  memcpy(res.id, rh.op.id, sizeof(res.id));
  res.outcome = Outcome::Rejected;
  ServerState later{Purpose::ReadingHabits, false, 3};
  CHECK(book.apply(&later, 1, &res, 1));
  CHECK(!rh.effective() && !rh.op.used() && rh.version == 3);

  // An unknown op id or an unknown outcome leaves the pending op alone.
  CHECK(book.set(Purpose::Memory, true, fakeRandom));
  OpResult stray;
  memcpy(stray.id, kOther, kUuidLen + 1);
  stray.outcome = Outcome::Applied;
  book.apply(nullptr, 0, &stray, 1);
  CHECK(book.entry(Purpose::Memory).op.used());
  OpResult unknown;
  memcpy(unknown.id, book.entry(Purpose::Memory).op.id, kUuidLen + 1);
  unknown.outcome = Outcome::Unknown;
  book.apply(nullptr, 0, &unknown, 1);
  CHECK(book.entry(Purpose::Memory).op.used());
  // A state without an outcome updates the base but keeps the overlay.
  ServerState memBase{Purpose::Memory, false, 5};
  book.apply(&memBase, 1, nullptr, 0);
  CHECK(book.entry(Purpose::Memory).effective() && book.entry(Purpose::Memory).version == 5);

  // Asked + clear: everything off (pending revokes) and the one-time question forgotten.
  book.markAsked(Purpose::ReadingHabits);
  CHECK(book.entry(Purpose::ReadingHabits).asked);
  CHECK(book.clear(fakeRandom));
  CHECK(!book.entry(Purpose::ReadingHabits).asked);
  CHECK(!book.entry(Purpose::Memory).effective() && book.entry(Purpose::Memory).op.used());

  // The file round-trips; a flipped byte or another magic is rejected.
  char file[ConsentBook::kMaxFileBytes];
  const size_t n = book.encode(file, sizeof(file));
  CHECK(n > 0);
  ConsentBook back;
  CHECK(back.decode(file, n));
  CHECK(std::string(back.owner()) == kOwner);
  for (int i = 0; i < kPurposes; ++i) {
    const auto& a = book.entry(static_cast<Purpose>(i));
    const auto& b = back.entry(static_cast<Purpose>(i));
    CHECK(a.granted == b.granted && a.version == b.version && a.asked == b.asked && a.op.used() == b.op.used() &&
          a.op.granted == b.op.granted && a.op.base == b.op.base && strcmp(a.op.id, b.op.id) == 0);
  }
  std::string bad(file, n);
  bad[bad.find("owner") + 7] ^= 1;
  CHECK(!back.decode(bad.data(), bad.size()) && back.owner()[0] == 0);
  std::string magic(file, n);
  magic[3] = 'X';
  CHECK(!back.decode(magic.data(), magic.size()));
  CHECK(!back.decode(file, n - 1));  // truncated
  CHECK(!back.decode("", 0));
  // A purpose of a later firmware is skipped (with a valid CRC).
  {
    ConsentBook fresh;
    fresh.reset(kOwner);
    char base[ConsentBook::kMaxFileBytes];
    size_t len = fresh.encode(base, sizeof(base));
    std::string body(base, len);
    body = body.substr(0, body.find("crc "));
    body += "future_purpose 1 9 1 - 0 0\n";
    char crc[24];
    std::snprintf(crc, sizeof(crc), "crc %08lx\n",
                  static_cast<unsigned long>(readingstats::crc32(reinterpret_cast<const uint8_t*>(body.data()), body.size())));
    body += crc;
    CHECK(back.decode(body.data(), body.size()));
    CHECK(!back.entry(Purpose::ReadingHabits).effective());
  }
  // Tokens.
  Purpose p;
  CHECK(purposeFromToken("memory", p) && p == Purpose::Memory && !purposeFromToken("titles", p));
  Outcome o;
  CHECK(outcomeFromToken("noop", o) && o == Outcome::Noop && !outcomeFromToken("x", o));
  CHECK(isUuid(kOwner) && !isUuid("11111111-1111-4111-8111-11111111111G") && !isUuid("11111111111141118111111111111111"));
}
}  // namespace

int main() {
  projection();
  period();
  consent();
  if (failures) {
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
  }
  std::puts("agent core: OK");
  return 0;
}
