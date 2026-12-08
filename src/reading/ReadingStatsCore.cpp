#include "ReadingStatsCore.h"

#include <algorithm>
#include <cstring>

namespace readingstats {

// ---- calendar ---------------------------------------------------------------

// Howard Hinnant's days_from_civil / civil_from_days.
int32_t daysFromCivil(int year, const int month, const int day) {
  year -= month <= 2;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const int yoe = year - era * 400;
  const int doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

void civilFromDays(int32_t days, int& year, int& month, int& day) {
  days += 719468;
  const int32_t era = (days >= 0 ? days : days - 146096) / 146097;
  const int doe = static_cast<int>(days - era * 146097);
  const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int mp = (5 * doy + 2) / 153;
  day = doy - (153 * mp + 2) / 5 + 1;
  month = mp < 10 ? mp + 3 : mp - 9;
  year = static_cast<int>(yoe + era * 400) + (month <= 2);
}

// ---- helpers ----------------------------------------------------------------

uint64_t fnv1a64(const char* text, uint64_t hash) {
  for (const char* p = text ? text : ""; *p; ++p) {
    hash ^= static_cast<uint8_t>(*p);
    hash *= 0x100000001b3ULL;
  }
  return hash;
}

void copyUtf8(char* dst, const size_t cap, const char* src) {
  if (!dst || cap == 0) return;
  std::memset(dst, 0, cap);
  size_t n = src ? std::strlen(src) : 0;
  if (n >= cap) {
    n = cap - 1;
    // src[n] is the first byte left out; a continuation byte there means the
    // character it belongs to started earlier: leave all of it out.
    while (n > 0 && (static_cast<uint8_t>(src[n]) & 0xC0) == 0x80) --n;
  }
  if (n) std::memcpy(dst, src, n);
}

uint32_t crc32(const uint8_t* data, const size_t size, uint32_t crc) {
  crc = ~crc;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320U & (0U - (crc & 1U)));
  }
  return ~crc;
}

// ---- ActivityClock ----------------------------------------------------------

uint32_t ActivityClock::tick(const uint32_t now, const bool visible, const bool event) {
  // Text that just came on screen (the book opened, a menu closed) starts a gap.
  if (visible && !visible_) activeAt_ = now;
  uint32_t seconds = 0;
  if (visible && visible_) {
    const uint32_t before = previous_ - activeAt_;  // of this gap, already counted
    const uint32_t elapsed = now - previous_;
    const uint32_t allowed = before < kGapCapMs ? std::min(elapsed, kGapCapMs - before) : 0;
    remainderMs_ += allowed;
    seconds = remainderMs_ / 1000;
    remainderMs_ %= 1000;
  }
  if (event) activeAt_ = now;
  previous_ = now;
  visible_ = visible;
  return seconds;
}

// ---- Store ------------------------------------------------------------------

namespace {

constexpr char kMagic[4] = {'B', 'R', 'S', 'T'};

void put16(uint8_t* p, const uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* p, const uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
uint32_t get32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
         static_cast<uint32_t>(p[3]) << 24;
}

// A field read from the file: NUL-terminated within its size.
void copyField(char* dst, const size_t cap, const uint8_t* src) {
  std::memcpy(dst, src, cap);
  dst[cap - 1] = 0;
}

// Writes through to a sink while keeping the CRC.
struct CrcSink {
  ByteSink& out;
  uint32_t crc = 0;
  bool put(const uint8_t* data, const size_t size) {
    crc = crc32(data, size, crc);
    return out.write(data, size);
  }
};
struct CrcSource {
  ByteSource& in;
  uint32_t crc = 0;
  bool get(uint8_t* data, const size_t size) {
    if (!in.read(data, size)) return false;
    crc = crc32(data, size, crc);
    return true;
  }
};

}  // namespace

int Store::slot(const int32_t day) {
  const int s = static_cast<int>(day % kDays);
  return s < 0 ? s + kDays : s;
}

void Store::reset(const char* account, const char* hardwareId) {
  for (auto& d : days_) d = DayRecord{};
  for (auto& b : books_) b = BookRecord{};
  copyUtf8(account_, sizeof(account_), account);
  copyUtf8(hardware_, sizeof(hardware_), hardwareId);
  total_ = held_ = lastSyncAt_ = 0;
  best_ = 0;
}

void Store::setAccount(const char* account) { copyUtf8(account_, sizeof(account_), account); }

bool Store::addDay(const int32_t day, int hour, uint32_t seconds, const bool newSession) {
  if (day == kNoDay || seconds == 0) return false;
  DayRecord& d = days_[slot(day)];
  if (d.used() && d.day > day) return false;  // older than the window
  if (d.day != day) {
    // A day 400 or more days older made room. Its upload is moot by now.
    const uint32_t rev = d.rev;
    d = DayRecord{};
    d.day = day;
    d.rev = d.syncedRev = rev;  // keeps rev moving, so a late acknowledgement cannot match
  }
  const bool belowBefore = d.seconds < kStreakSeconds;
  seconds = std::min(seconds, kDaySeconds - std::min(d.seconds, kDaySeconds));
  if (seconds == 0 && !newSession) return false;
  d.seconds += seconds;
  hour = std::clamp(hour, 0, 23);
  d.hours[hour] = static_cast<uint16_t>(std::min<uint32_t>(d.hours[hour] + seconds, 3600));
  if (newSession && d.sessions < UINT16_MAX) ++d.sessions;
  ++d.rev;
  if (belowBefore && d.seconds >= kStreakSeconds) best_ = static_cast<uint16_t>(std::min(bestStreak(), 0xFFFF));
  return true;
}

int Store::findBook(const char* key) const {
  if (!key || !key[0]) return -1;
  for (int i = 0; i < kMaxBooks; ++i)
    if (books_[i].used() && std::strncmp(books_[i].key, key, kKeyLen) == 0) return i;
  return -1;
}

int Store::book(const char* key, const char* title, const int keep) {
  if (!key || !key[0]) return -1;
  int i = findBook(key);
  if (i >= 0) {
    char t[kTitleLen];
    copyUtf8(t, sizeof(t), title);
    if (t[0] && std::strcmp(t, books_[i].title) != 0) {
      std::memcpy(books_[i].title, t, sizeof(t));
      ++books_[i].rev;
    }
    return i;
  }
  for (i = 0; i < kMaxBooks; ++i)
    if (!books_[i].used()) break;
  if (i == kMaxBooks) {
    // Full: the least read book makes room, one the cloud already has first.
    int victim = -1;
    for (int j = 0; j < kMaxBooks; ++j) {
      if (j == keep) continue;
      if (victim < 0) {
        victim = j;
        continue;
      }
      const BookRecord& a = books_[j];
      const BookRecord& b = books_[victim];
      if (a.pending() != b.pending() ? !a.pending() : a.seconds < b.seconds) victim = j;
    }
    if (victim < 0) return -1;
    i = victim;
  }
  const uint32_t rev = books_[i].rev;
  books_[i] = BookRecord{};
  copyUtf8(books_[i].key, kKeyLen, key);
  copyUtf8(books_[i].title, kTitleLen, title);
  books_[i].rev = books_[i].syncedRev = rev;  // no seconds yet: nothing to upload
  return i;
}

void Store::addBook(const int index, const uint32_t seconds, const uint32_t epoch) {
  if (index < 0 || index >= kMaxBooks || !books_[index].used()) return;
  BookRecord& b = books_[index];
  b.seconds = seconds > UINT32_MAX - b.seconds ? UINT32_MAX : b.seconds + seconds;
  if (epoch) b.lastReadAt = epoch;
  ++b.rev;
}

const DayRecord* Store::findDay(const int32_t day) const {
  if (day == kNoDay) return nullptr;
  const DayRecord& d = days_[slot(day)];
  return d.day == day ? &d : nullptr;
}

uint32_t Store::daySeconds(const int32_t day) const {
  const DayRecord* d = findDay(day);
  return d ? d->seconds : 0;
}

uint32_t Store::rangeSeconds(const int32_t from, const int32_t to) const {
  uint32_t sum = 0;
  for (int32_t d = from; d <= to && d - from < kDays; ++d) sum += daySeconds(d);
  return sum;
}

int Store::runEndingAt(const int32_t day) const {
  int run = 0;
  for (int32_t d = day; run < kDays && daySeconds(d) >= kStreakSeconds; --d) ++run;
  return run;
}

int Store::currentStreak(const int32_t today) const {
  if (today == kNoDay) return 0;
  return runEndingAt(daySeconds(today) >= kStreakSeconds ? today : today - 1);
}

int Store::bestStreak() const {
  int32_t newest = kNoDay;
  for (const auto& d : days_)
    if (d.used() && d.day > newest) newest = d.day;
  int best = best_, run = 0;
  if (newest != kNoDay) {
    for (int32_t d = newest - kDays + 1; d <= newest; ++d) {
      run = daySeconds(d) >= kStreakSeconds ? run + 1 : 0;
      best = std::max(best, run);
    }
  }
  return best;
}

int Store::bookCount() const {
  int n = 0;
  for (const auto& b : books_) n += b.used();
  return n;
}

bool Store::pending() const {
  for (const auto& d : days_)
    if (d.pending()) return true;
  for (const auto& b : books_)
    if (b.pending()) return true;
  return false;
}

void Store::markDaySynced(const int32_t day, const uint32_t rev) {
  DayRecord& d = days_[slot(day)];
  // rev only grows while the slot keeps its day; a recycled slot never matches.
  if (d.day == day && rev - d.syncedRev <= d.rev - d.syncedRev) d.syncedRev = rev;
}

void Store::markBookSynced(const char* key, const uint32_t rev) {
  const int i = findBook(key);
  if (i < 0) return;
  BookRecord& b = books_[i];
  if (rev - b.syncedRev <= b.rev - b.syncedRev) b.syncedRev = rev;
}

bool Store::encode(ByteSink& out) const {
  int dayCount = 0;
  for (const auto& d : days_) dayCount += d.used();
  const int books = bookCount();
  CrcSink sink{out};
  uint8_t h[kHeaderSize] = {};
  std::memcpy(h, kMagic, sizeof(kMagic));
  put16(h + 4, kVersion);
  put16(h + 6, static_cast<uint16_t>(dayCount));
  put16(h + 8, static_cast<uint16_t>(books));
  put16(h + 10, static_cast<uint16_t>(std::min(bestStreak(), 0xFFFF)));
  put32(h + 12, total_);
  put32(h + 16, held_);
  put32(h + 20, lastSyncAt_);
  std::memcpy(h + 32, account_, kAccountLen);
  std::memcpy(h + 96, hardware_, kHardwareLen);
  if (!sink.put(h, sizeof(h))) return false;
  for (const auto& d : days_) {
    if (!d.used()) continue;
    uint8_t r[kDayRecordSize] = {};
    put32(r, static_cast<uint32_t>(d.day));
    put32(r + 4, d.seconds);
    put16(r + 8, d.sessions);
    put32(r + 12, d.rev);
    put32(r + 16, d.syncedRev);
    for (int i = 0; i < 24; ++i) put16(r + 20 + i * 2, d.hours[i]);
    if (!sink.put(r, sizeof(r))) return false;
  }
  for (const auto& b : books_) {
    if (!b.used()) continue;
    uint8_t r[kBookRecordSize] = {};
    std::memcpy(r, b.key, kKeyLen);
    std::memcpy(r + kKeyLen, b.title, kTitleLen);
    uint8_t* p = r + kKeyLen + kTitleLen;
    put32(p, b.seconds);
    put32(p + 4, b.lastReadAt);
    put32(p + 8, b.rev);
    put32(p + 12, b.syncedRev);
    if (!sink.put(r, sizeof(r))) return false;
  }
  uint8_t crc[4];
  put32(crc, sink.crc);
  return out.write(crc, sizeof(crc));
}

bool Store::decode(ByteSource& in) {
  CrcSource src{in};
  uint8_t h[kHeaderSize];
  const auto fail = [this] {
    reset("", "");
    return false;
  };
  if (!src.get(h, sizeof(h)) || std::memcmp(h, kMagic, sizeof(kMagic)) != 0 || get16(h + 4) != kVersion) return fail();
  const int dayCount = get16(h + 6), books = get16(h + 8);
  if (dayCount > kDays || books > kMaxBooks) return fail();
  reset("", "");
  best_ = get16(h + 10);
  total_ = get32(h + 12);
  held_ = get32(h + 16);
  lastSyncAt_ = get32(h + 20);
  copyField(account_, kAccountLen, h + 32);
  copyField(hardware_, kHardwareLen, h + 96);
  for (int i = 0; i < dayCount; ++i) {
    uint8_t r[kDayRecordSize];
    if (!src.get(r, sizeof(r))) return fail();
    DayRecord d;
    d.day = static_cast<int32_t>(get32(r));
    d.seconds = std::min(get32(r + 4), kDaySeconds);
    d.sessions = get16(r + 8);
    d.rev = get32(r + 12);
    d.syncedRev = get32(r + 16);
    for (int k = 0; k < 24; ++k) d.hours[k] = std::min<uint16_t>(get16(r + 20 + k * 2), 3600);
    if (d.day == kNoDay) continue;
    DayRecord& s = days_[slot(d.day)];
    if (!s.used() || s.day < d.day) s = d;
  }
  for (int i = 0; i < books; ++i) {
    uint8_t r[kBookRecordSize];
    if (!src.get(r, sizeof(r))) return fail();
    BookRecord& b = books_[i];
    copyField(b.key, kKeyLen, r);
    copyField(b.title, kTitleLen, r + kKeyLen);
    const uint8_t* p = r + kKeyLen + kTitleLen;
    b.seconds = get32(p);
    b.lastReadAt = get32(p + 4);
    b.rev = get32(p + 8);
    b.syncedRev = get32(p + 12);
  }
  const uint32_t expected = src.crc;
  uint8_t crc[4];
  if (!in.read(crc, sizeof(crc)) || get32(crc) != expected) return fail();
  return true;
}

// ---- Pending ----------------------------------------------------------------

void Pending::add(const uint32_t nowMs, const uint32_t seconds, const uint32_t session) {
  if (seconds == 0) return;
  constexpr uint32_t kSlotMs = 5UL * 60 * 1000;
  if (count_ > 0) {
    Slot& last = slots_[count_ - 1];
    if (count_ == kSlots || (last.session == session && nowMs - last.atMs < kSlotMs)) {
      last.seconds += seconds;
      return;
    }
  }
  slots_[count_++] = Slot{nowMs, seconds, session};
}

uint32_t Pending::total() const {
  uint32_t sum = 0;
  for (int i = 0; i < count_; ++i) sum += slots_[i].seconds;
  return sum;
}

// ---- Recorder ---------------------------------------------------------------

bool Recorder::file(Store& store, const uint32_t epoch, const uint32_t seconds, const uint32_t session,
                    const LocalTimeFn local) {
  int32_t day = kNoDay;
  int hour = 0;
  if (!local || !local(epoch, day, hour)) return false;
  // Session 0: held seconds of an unknown session; they never start one.
  const bool newSession = session != 0 && !(session == filedSession_ && day == filedDay_);
  if (!store.addDay(day, hour, seconds, newSession)) return false;
  if (session != 0) {
    filedSession_ = session;
    filedDay_ = day;
  }
  return true;
}

bool Recorder::credit(Store& store, const int book, const uint32_t seconds, const uint32_t nowMs,
                      const uint32_t epoch, const LocalTimeFn local) {
  if (seconds == 0) return false;
  store.addTotal(seconds);
  store.addBook(book, seconds, epoch);
  int32_t day = kNoDay;
  int hour = 0;
  if (epoch && local && local(epoch, day, hour)) {
    settle(store, nowMs, epoch, local);
    file(store, epoch, seconds, session_, local);
  } else {
    pending_.add(nowMs, seconds, session_);
  }
  return true;
}

bool Recorder::settle(Store& store, const uint32_t nowMs, const uint32_t epoch, const LocalTimeFn local) {
  int32_t day = kNoDay;
  int hour = 0;
  if (!epoch || !local || !local(epoch, day, hour)) return false;
  if (pending_.empty() && store.held() == 0) return false;
  for (int i = 0; i < pending_.count(); ++i) {
    const Pending::Slot& s = pending_.at(i);
    const uint32_t back = (nowMs - s.atMs) / 1000;
    file(store, epoch > back ? epoch - back : epoch, s.seconds, s.session, local);
  }
  pending_.clear();
  if (const uint32_t held = store.held()) {
    file(store, epoch, held, 0, local);
    store.setHeld(0);
  }
  return true;
}

void Recorder::park(Store& store) {
  store.setHeld(store.held() + pending_.total());
  pending_.clear();
  filedSession_ = 0;
  filedDay_ = kNoDay;
}

}  // namespace readingstats
