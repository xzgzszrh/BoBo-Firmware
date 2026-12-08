// Host regressions for src/reading/ReadingStatsCore.cpp (阅读统计: counting, filing, the file).
// run_tests.py compiles the production file as it is (-fno-exceptions -fno-rtti -Werror) and runs
// each scenario in its own process. `replay` reads a trace on stdin and prints what was filed, for
// simulate_time_accounting.py to compare with its own model of the rules.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "reading/ReadingStatsCore.h"

using namespace readingstats;

#define CHECK(cond, ...)                                            \
  do {                                                              \
    if (!(cond)) {                                                  \
      std::printf("FAIL %s:%d: %s\n  ", __FILE__, __LINE__, #cond); \
      std::printf(__VA_ARGS__);                                     \
      std::printf("\n");                                            \
      std::exit(1);                                                 \
    }                                                               \
  } while (0)

namespace {

constexpr int64_t kOffset = 8 * 3600;  // the device's timezone in these tests: UTC+8

bool local(const uint32_t epoch, int32_t& day, int& hour) {
  const int64_t t = static_cast<int64_t>(epoch) + kOffset;
  day = static_cast<int32_t>(t / 86400);
  hour = static_cast<int>((t % 86400) / 3600);
  return true;
}
bool never(uint32_t, int32_t&, int&) { return false; }

// Epoch of a local time (UTC+8).
uint32_t at(const int y, const int mo, const int d, const int h, const int mi, const int s = 0) {
  return static_cast<uint32_t>(static_cast<int64_t>(daysFromCivil(y, mo, d)) * 86400 + h * 3600 + mi * 60 + s -
                               kOffset);
}

struct VecSink final : ByteSink {
  std::vector<uint8_t> data;
  bool write(const uint8_t* p, const size_t n) override {
    data.insert(data.end(), p, p + n);
    return true;
  }
};
struct VecSource final : ByteSource {
  const std::vector<uint8_t>& data;
  size_t pos = 0;
  explicit VecSource(const std::vector<uint8_t>& d) : data(d) {}
  bool read(uint8_t* p, const size_t n) override {
    if (pos + n > data.size()) return false;
    std::memcpy(p, data.data() + pos, n);
    pos += n;
    return true;
  }
};

// Stores are ~52 KB: static, never on the stack.
Store& storeA() {
  static Store s;
  return s;
}
Store& storeB() {
  static Store s;
  return s;
}

// The clock sampled every stepMs from `from` to `to`; events at the given ms.
uint32_t run(ActivityClock& clock, const uint32_t from, const uint32_t to, const uint32_t stepMs, const bool visible,
             const std::vector<uint32_t>& events = {}) {
  uint32_t seconds = 0;
  size_t next = 0;
  for (uint32_t t = from; t <= to; t += stepMs) {
    bool event = false;
    while (next < events.size() && events[next] <= t) {
      event = true;
      ++next;
    }
    seconds += clock.tick(t, visible, event);
  }
  return seconds;
}

void calendar() {
  CHECK(daysFromCivil(1970, 1, 1) == 0, "epoch day");
  CHECK(daysFromCivil(2000, 3, 1) == 11017, "2000-03-01");
  for (int32_t d = -1000; d < 40000; d += 37) {
    int y, m, dd;
    civilFromDays(d, y, m, dd);
    CHECK(daysFromCivil(y, m, dd) == d, "round trip %d", d);
  }
  CHECK(weekdayMon0(0) == 3, "1970-01-01 is a Thursday");
  CHECK(weekdayMon0(daysFromCivil(2026, 11, 16)) == 0, "2026-11-16 is a Monday");
  CHECK(weekdayMon0(-1) == 2, "1969-12-31 is a Wednesday");
  char buf[8];
  copyUtf8(buf, sizeof(buf), "读书笔记");  // 3 bytes each: two fit in 7
  CHECK(std::strcmp(buf, "读书") == 0, "cut on a character boundary: %s", buf);
  copyUtf8(buf, sizeof(buf), "abc");
  CHECK(std::strcmp(buf, "abc") == 0, "short text");
  CHECK(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u, "CRC-32 check value");
}

void clockRules() {
  // Reading with a page every 40 s: all of it counts.
  {
    ActivityClock c;
    std::vector<uint32_t> pages;
    for (uint32_t t = 0; t <= 30 * 60000; t += 40000) pages.push_back(t);
    const uint32_t s = run(c, 0, 30 * 60000, 100, true, pages);
    CHECK(s == 1800, "30 min of page turns: %u s", s);
  }
  // One page left for 12 minutes: five of them count.
  {
    ActivityClock c;
    const uint32_t s = run(c, 0, 12 * 60000, 1000, true, {0});
    CHECK(s == 300, "an idle page counts 5 min, got %u", s);
  }
  // Events at 0, 299 s and 600 s, sampled to 900 s: 299 + 300 + 300.
  {
    ActivityClock c;
    const uint32_t s = run(c, 0, 900000, 1000, true, {0, 299000, 600000});
    CHECK(s == 899, "gaps capped one by one: %u", s);
  }
  // A menu for three minutes in the middle: not counted, and closing it starts a new gap.
  {
    ActivityClock c;
    uint32_t s = run(c, 0, 120000, 1000, true, {0});
    s += run(c, 121000, 300000, 1000, false);
    s += run(c, 301000, 600000, 1000, true);
    CHECK(s == 120 + 299, "menu time excluded: %u", s);
  }
  // Sub-second samples add up exactly.
  {
    ActivityClock c;
    const uint32_t s = run(c, 0, 10000, 250, true, {0});
    CHECK(s == 10, "remainder carried: %u", s);
  }
  // Never visible: nothing.
  {
    ActivityClock c;
    CHECK(run(c, 0, 600000, 1000, false, {0, 1000}) == 0, "hidden text");
  }
}

void ring() {
  Store& s = storeA();
  s.reset("id:a", "bobo-000000000001");
  const int32_t d0 = daysFromCivil(2026, 11, 19);
  CHECK(s.addDay(d0, 9, 600, true), "first day");
  CHECK(s.addDay(d0, 9, 600, false), "same day");
  CHECK(s.daySeconds(d0) == 1200 && s.findDay(d0)->sessions == 1 && s.findDay(d0)->hours[9] == 1200, "filed");
  CHECK(s.addDay(d0, 9, 5000, false) && s.findDay(d0)->hours[9] == 3600, "an hour holds at most 3600 s");
  CHECK(s.addDay(d0, 10, 90000, false) && s.daySeconds(d0) == 86400, "a day holds at most 86400 s");
  CHECK(s.addDay(d0 + kDays - 1, 0, 60, true), "the window's far end");
  CHECK(s.daySeconds(d0) == 86400, "still there");
  CHECK(s.addDay(d0 + kDays, 0, 60, true), "one more day recycles the oldest slot");
  CHECK(s.daySeconds(d0) == 0 && !s.findDay(d0), "the oldest day left the window");
  CHECK(!s.addDay(d0, 0, 60, true), "a day older than the window is refused");
  CHECK(s.rangeSeconds(d0 + kDays - 1, d0 + kDays) == 120, "range");
}

void streaks() {
  Store& s = storeA();
  s.reset("id:a", "hw");
  const int32_t t = daysFromCivil(2026, 11, 19);
  for (int i = 1; i <= 5; ++i) s.addDay(t - i, 20, 600, true);  // five days before today
  s.addDay(t - 7, 20, 600, true);
  s.addDay(t - 6, 20, 59, true);  // under a minute: breaks the run
  CHECK(s.currentStreak(t) == 5, "today not read yet: the run up to yesterday, got %d", s.currentStreak(t));
  s.addDay(t, 8, 30, true);
  CHECK(s.currentStreak(t) == 5, "half a minute today does not count, got %d", s.currentStreak(t));
  s.addDay(t, 8, 30, false);
  CHECK(s.currentStreak(t) == 6, "a minute today extends it, got %d", s.currentStreak(t));
  CHECK(s.currentStreak(t + 2) == 0, "a missed day ends it");
  CHECK(s.bestStreak() == 6, "best %d", s.bestStreak());
  // The best run is remembered after it leaves the window.
  s.addDay(t + kDays + 10, 8, 600, true);
  CHECK(s.bestStreak() == 6, "remembered best %d", s.bestStreak());
}

void books() {
  Store& s = storeA();
  s.reset("id:a", "hw");
  const int first = s.book("wr:1", "三体");
  CHECK(first >= 0 && !s.bookSlot(first).pending(), "a new book has nothing to upload");
  s.addBook(first, 100, 0);
  CHECK(s.bookSlot(first).pending() && s.bookSlot(first).lastReadAt == 0, "time without a clock");
  s.addBook(first, 5, 1800000000u);
  CHECK(s.bookSlot(first).seconds == 105 && s.bookSlot(first).lastReadAt == 1800000000u, "added");
  CHECK(s.book("wr:1", "三体（全集）") == first && std::strcmp(s.bookSlot(first).title, "三体（全集）") == 0,
        "the title follows the book");
  // Fill the table; book i read i+1000 s; mark all but one as uploaded.
  char key[16];
  for (int i = 0; i < kMaxBooks - 1; ++i) {
    std::snprintf(key, sizeof(key), "lp:%d", i);
    const int b = s.book(key, key);
    s.addBook(b, static_cast<uint32_t>(i) + 1000, 0);
    s.markBookSynced(key, s.bookSlot(b).rev);
  }
  CHECK(s.bookCount() == kMaxBooks, "full: %d", s.bookCount());
  // wr:1 (105 s, not uploaded) is the least read but has not reached the cloud: lp:0 makes room.
  const int added = s.book("lp:new", "new", -1);
  CHECK(added >= 0 && s.findBook("lp:0") < 0 && s.findBook("wr:1") >= 0, "an uploaded book makes room first");
  // `keep` is never dropped.
  s.markBookSynced("wr:1", s.bookSlot(s.findBook("wr:1")).rev);
  const int kept = s.findBook("wr:1");
  s.book("lp:newer", "newer", kept);
  CHECK(s.findBook("wr:1") == kept, "kept");
  CHECK(s.book("", "x") == -1, "no key");
}

void file() {
  Store& a = storeA();
  a.reset("id:1234", "bobo-a1b2c3d4e5f6");
  const int32_t d = daysFromCivil(2026, 11, 19);
  a.addDay(d, 21, 1834, true);
  a.addDay(d - 3, 7, 61, true);
  const int b = a.book("lp:00ff", "测试书名");
  a.addBook(b, 1895, 1800000000u);
  a.addTotal(1895);
  a.setHeld(42);
  a.setLastSyncAt(1799999999u);
  a.markDaySynced(d - 3, a.findDay(d - 3)->rev);
  VecSink sink;
  CHECK(a.encode(sink), "encode");
  CHECK(sink.data.size() == kHeaderSize + 2 * kDayRecordSize + kBookRecordSize + 4, "size %zu", sink.data.size());
  Store& c = storeB();
  {
    VecSource src(sink.data);
    CHECK(c.decode(src), "decode");
  }
  CHECK(std::strcmp(c.account(), "id:1234") == 0 && std::strcmp(c.hardwareId(), "bobo-a1b2c3d4e5f6") == 0, "ids");
  CHECK(c.daySeconds(d) == 1834 && c.findDay(d)->hours[21] == 1834 && c.findDay(d)->sessions == 1, "day");
  CHECK(!c.findDay(d - 3)->pending() && c.findDay(d)->pending(), "upload state kept");
  CHECK(c.totalSeconds() == 1895 && c.held() == 42 && c.lastSyncAt() == 1799999999u, "header");
  const int cb = c.findBook("lp:00ff");
  CHECK(cb >= 0 && c.bookSlot(cb).seconds == 1895 && std::strcmp(c.bookSlot(cb).title, "测试书名") == 0, "book");
  // A flipped byte, a short file, another version: refused, and the store is empty after.
  for (const size_t pos : {size_t{40}, kHeaderSize + 5, sink.data.size() - 1}) {
    std::vector<uint8_t> bad = sink.data;
    bad[pos] ^= 0x10;
    VecSource src(bad);
    CHECK(!c.decode(src) && c.totalSeconds() == 0 && !c.findDay(d), "corruption at %zu", pos);
  }
  {
    std::vector<uint8_t> shorter(sink.data.begin(), sink.data.end() - 5);
    VecSource src(shorter);
    CHECK(!c.decode(src), "truncated");
  }
  {
    std::vector<uint8_t> other = sink.data;
    other[4] = 9;
    VecSource src(other);
    CHECK(!c.decode(src), "version");
  }
  // A full store stays within the advertised size.
  Store& f = storeB();
  f.reset("id:x", "hw");
  char key[16];
  for (int i = 0; i < kDays; ++i) f.addDay(d - i, i % 24, 100, true);
  for (int i = 0; i < kMaxBooks; ++i) {
    std::snprintf(key, sizeof(key), "lp:%d", i);
    f.addBook(f.book(key, "一本很长很长很长很长很长很长很长很长很长很长很长很长的书的名字"), 10, 0);
  }
  VecSink full;
  CHECK(f.encode(full) && full.data.size() == kMaxFileSize, "full file %zu of %zu", full.data.size(), kMaxFileSize);
}

void pending() {
  // Reading from 23:50 to 00:10 with no clock; the clock comes at 00:15 (5 min after).
  Store& s = storeA();
  s.reset("id:a", "hw");
  Recorder r;
  r.openSession();
  const int b = s.book("wr:9", "x");
  uint32_t ms = 1000;
  for (int i = 0; i < 20 * 60; ++i, ms += 1000) r.credit(s, b, 1, ms, 0, &local);
  CHECK(s.pending() == true && r.pending().total() == 1200 && s.findDay(daysFromCivil(2026, 11, 19)) == nullptr,
        "held while the clock is not trusted");
  ms += 5 * 60 * 1000;
  const uint32_t now = at(2026, 11, 20, 0, 15);
  CHECK(r.settle(s, ms, now, &local), "settled");
  const int32_t d1 = daysFromCivil(2026, 11, 19), d2 = d1 + 1;
  CHECK(s.daySeconds(d1) == 600 && s.findDay(d1)->hours[23] == 600, "23:50-24:00 on the 19th: %u",
        s.daySeconds(d1));
  CHECK(s.daySeconds(d2) == 600 && s.findDay(d2)->hours[0] == 600, "00:00-00:10 on the 20th: %u", s.daySeconds(d2));
  CHECK(s.findDay(d1)->sessions == 1 && s.findDay(d2)->sessions == 1, "one session on each day");
  CHECK(s.totalSeconds() == 1200 && s.bookSlot(b).seconds == 1200, "book and total at once");
  CHECK(r.pending().empty(), "nothing left");
  // Never a clock until the sleep: the seconds are kept and filed at the next trusted time.
  Recorder r2;
  r2.openSession();
  for (int i = 0; i < 90; ++i) r2.credit(s, b, 1, 5000 + i * 1000, 0, &local);
  r2.park(s);
  CHECK(s.held() == 90 && r2.pending().empty(), "parked %u", s.held());
  Recorder boot;  // the next boot
  CHECK(!boot.settle(s, 100, 0, &local), "still no clock");
  CHECK(!boot.settle(s, 100, now, &never), "no local time");
  const uint32_t later = at(2026, 11, 20, 8, 30);
  CHECK(boot.settle(s, 200, later, &local) && s.held() == 0, "held filed");
  CHECK(s.daySeconds(d2) == 690 && s.findDay(d2)->hours[8] == 90 && s.findDay(d2)->sessions == 1,
        "filed at the trusted time, no session of its own");
}

void sessions() {
  Store& s = storeA();
  s.reset("id:a", "hw");
  Recorder r;
  r.openSession();
  const int32_t d = daysFromCivil(2026, 11, 19);
  r.credit(s, -1, 30, 0, at(2026, 11, 19, 23, 59, 0), &local);
  r.credit(s, -1, 30, 0, at(2026, 11, 20, 0, 0, 30), &local);
  CHECK(s.findDay(d)->sessions == 1 && s.findDay(d + 1)->sessions == 1, "a session over midnight counts on both days");
  r.credit(s, -1, 30, 0, at(2026, 11, 20, 0, 5), &local);
  CHECK(s.findDay(d + 1)->sessions == 1, "same session");
  r.openSession();
  r.credit(s, -1, 30, 0, at(2026, 11, 20, 0, 9), &local);
  CHECK(s.findDay(d + 1)->sessions == 2, "a new book opened: a new session");
}

void synced() {
  Store& s = storeA();
  s.reset("id:a", "hw");
  const int32_t d = daysFromCivil(2026, 11, 19);
  s.addDay(d, 9, 60, true);
  const uint32_t rev = s.findDay(d)->rev;
  s.addDay(d, 9, 60, false);  // read on while the upload was in flight
  s.markDaySynced(d, rev);
  CHECK(s.findDay(d)->pending(), "a later change still needs uploading");
  s.markDaySynced(d, s.findDay(d)->rev);
  CHECK(!s.findDay(d)->pending() && !s.pending(), "all acknowledged");
  s.markDaySynced(d, s.findDay(d)->rev + 5);
  CHECK(s.findDay(d)->syncedRev == s.findDay(d)->rev, "an acknowledgement from the future is ignored");
  s.markDaySynced(d - 1, 1);
  CHECK(!s.findDay(d - 1), "an unknown day stays unknown");
}

// Trace replay for simulate_time_accounting.py:
//   O                    a book opened (a new session)
//   T <ms> <vis> <ev> <epoch>   a main-loop sample (epoch 0: clock not trusted)
//   S <ms> <epoch>       deep sleep: settle, park, write and read the file; a new boot follows
// Prints D <day> <seconds> <sessions> <24 hours>, then TOTAL, BOOK and HELD.
void replay() {
  Store& s = storeA();
  s.reset("id:replay", "hw");
  ActivityClock clock;
  Recorder* r = new Recorder();
  const int book = s.book("wr:1", "book");
  char line[128];
  while (std::fgets(line, sizeof(line), stdin)) {
    if (line[0] == 'O') {
      r->openSession();
    } else if (line[0] == 'T') {
      unsigned long ms = 0, epoch = 0;
      int vis = 0, ev = 0;
      CHECK(std::sscanf(line + 1, "%lu %d %d %lu", &ms, &vis, &ev, &epoch) == 4, "bad line %s", line);
      const uint32_t seconds = clock.tick(static_cast<uint32_t>(ms), vis != 0, ev != 0);
      if (seconds)
        r->credit(s, book, seconds, static_cast<uint32_t>(ms), static_cast<uint32_t>(epoch), &local);
      else
        r->settle(s, static_cast<uint32_t>(ms), static_cast<uint32_t>(epoch), &local);
    } else if (line[0] == 'S') {
      unsigned long ms = 0, epoch = 0;
      CHECK(std::sscanf(line + 1, "%lu %lu", &ms, &epoch) == 2, "bad line %s", line);
      r->settle(s, static_cast<uint32_t>(ms), static_cast<uint32_t>(epoch), &local);
      r->park(s);
      VecSink sink;
      CHECK(s.encode(sink), "encode");
      VecSource src(sink.data);
      CHECK(s.decode(src), "decode");
      clock.reset();
      delete r;
      r = new Recorder();
    }
  }
  for (int32_t day = INT32_MIN + 1;;) {
    // Days in order: the smallest day above `day - 1` each round.
    int32_t next = INT32_MAX;
    for (int i = 0; i < kDays; ++i)
      if (s.daySlot(i).used() && s.daySlot(i).day >= day && s.daySlot(i).day < next) next = s.daySlot(i).day;
    if (next == INT32_MAX) break;
    const DayRecord* d = s.findDay(next);
    std::printf("D %d %u %u", static_cast<int>(next), static_cast<unsigned>(d->seconds),
                static_cast<unsigned>(d->sessions));
    for (const uint16_t h : d->hours) std::printf(" %u", static_cast<unsigned>(h));
    std::printf("\n");
    day = next + 1;
  }
  std::printf("TOTAL %u\nBOOK %u\nHELD %u\nPENDING %u\n", static_cast<unsigned>(s.totalSeconds()),
              static_cast<unsigned>(s.bookSlot(book).seconds), static_cast<unsigned>(s.held()),
              static_cast<unsigned>(r->pending().total()));
  delete r;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string which = argc > 1 ? argv[1] : "";
  if (which == "calendar") calendar();
  else if (which == "clock") clockRules();
  else if (which == "ring") ring();
  else if (which == "streaks") streaks();
  else if (which == "books") books();
  else if (which == "file") file();
  else if (which == "pending") pending();
  else if (which == "sessions") sessions();
  else if (which == "synced") synced();
  else if (which == "replay") replay();
  else {
    std::printf("unknown scenario %s\n", which.c_str());
    return 2;
  }
  return 0;
}
