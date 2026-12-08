#include "ReadingStats.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <bobo/usb.h>
#include <I18n.h>
#include <Logging.h>
#include <SdPaths.h>
#include <bobo/os.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

#include <bobo/net.h>
#include "activities/weread/WeReadSession.h"
#include "network/BoBoCloud.h"
#include "util/PsramJson.h"
#include "util/TimeUtils.h"
#include <bobo/time.h>
namespace readingstats {
namespace {

constexpr uint32_t kFlushMs = 60UL * 1000;  // file writes while reading: at most this often
constexpr uint32_t kSettleMs = 1000;        // seconds waiting for the clock: it is asked this often
constexpr uint32_t kAccountRetryMs = 1000;  // the card was not ready for the account's file
// Uploads ride windows others open: a check-in's (onCheckin), or the radio up for anything
// else at least this long after the last upload.
constexpr uint32_t kSyncGapMs = 15UL * 60 * 1000;
constexpr uint32_t kSyncStack = 12 * 1024;  // TLS, like the other cloud workers
constexpr uint32_t kWifiWaitMs = 15000;
constexpr int kBatchDays = 31;   // a batch stays under ~8 KB of JSON
constexpr int kBatchBooks = 30;
constexpr int kMaxBatches = 16;  // 400 days and 200 books in one window
constexpr int kMaxOpenBooks = 4;

struct OpenBook {
  char key[kKeyLen] = {};
  char title[kTitleLen] = {};
};

// Guards store, recorder, dirty and the open books' slot: the upload task reads
// and acknowledges records, everything else runs on the main task.
std::mutex stateMutex;
Store* store = nullptr;  // in PSRAM, allocated with the first account, never freed
HalMemory::PsramBuffer storeMemory;
bool loaded = false;       // store holds the signed-in account (main task writes it)
bool loadBlocked = false;  // its file is there but unreadable: count nothing, never overwrite it
std::string accountKey;    // the account store holds, "" for none
uint32_t accountGen = UINT32_MAX;
uint32_t accountTryMs = 0;
uint32_t storeGen = 0;  // bumps whenever store changes hands (late acknowledgements are dropped)

ActivityClock activityClock;
Recorder recorder;
OpenBook openBooks[kMaxOpenBooks];
int openCount = 0;
int bookSlot = -1;  // the top open book's slot in store

std::atomic<bool> pageEvent{false};
bool dirty = false;
uint32_t lastWriteMs = 0;
uint32_t lastSettleMs = 0;

std::atomic<bool> syncRunning{false};
std::atomic<bool> syncWanted{false};
std::atomic<bool> syncCancel{false};
std::atomic<uint32_t> lastSyncMs{0};
std::atomic<uint32_t> refusedGen{UINT32_MAX};  // the cloud refused this store's upload (403 / 409 / 400)

bool localTime(const uint32_t epoch, int32_t& day, int& hour) {
  std::tm t{};
  if (!TimeUtils::getLocalDateTime(epoch, t)) return false;
  day = daysFromCivil(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  hour = t.tm_hour;
  return true;
}

// <kStatsDir>/<16 hex>.<ext>: one file per account on this device.
std::string pathFor(const std::string& account, const char* ext) {
  const uint64_t hash = fnv1a64(account.c_str(), fnv1a64("|", fnv1a64(bobocloud::hardwareId())));
  char name[40];
  snprintf(name, sizeof(name), "/%016llx.%s", static_cast<unsigned long long>(hash), ext);
  return std::string(sdpaths::kStatsDir) + name;
}

class FileSink final : public ByteSink {
 public:
  explicit FileSink(bobo::storage::File& file) : file_(file) {}
  bool write(const uint8_t* data, size_t size) override {
    while (size) {
      const size_t n = std::min(size, sizeof(buf_) - used_);
      memcpy(buf_ + used_, data, n);
      used_ += n;
      data += n;
      size -= n;
      if (used_ == sizeof(buf_) && !flush()) return false;
    }
    return true;
  }
  bool flush() {
    const size_t n = used_;
    used_ = 0;
    return n == 0 || file_.write(buf_, n) == n;
  }

 private:
  bobo::storage::File& file_;
  uint8_t buf_[512];
  size_t used_ = 0;
};

class FileSource final : public ByteSource {
 public:
  explicit FileSource(bobo::storage::File& file) : file_(file) {}
  bool read(uint8_t* data, const size_t size) override { return file_.read(data, size) == static_cast<int>(size); }

 private:
  bobo::storage::File& file_;
};

// The card is mounted and not handed to a computer as a USB drive.
bool cardFree() { return bobo::storage::ready() && bobo::usb::driveState() == bobo::usb::DriveState::Unsupported; }

bool saveLocked() {
  if (!loaded || loadBlocked) return false;
  lastWriteMs = bobo::time::millis();
  if (!cardFree()) return false;  // stays dirty
  const std::string path = pathFor(accountKey, "bin");
  const std::string tmp = pathFor(accountKey, "tmp");
  bobo::storage::File file;
  bool ok = bobo::storage::ensureDirectoryExists(sdpaths::kStatsDir) && bobo::storage::openFileForWrite("RSTAT", tmp, file);
  if (ok) {
    FileSink sink(file);
    ok = store->encode(sink) && sink.flush();
    ok = file.close() && ok;
  }
  ok = ok && bobo::storage::replaceFile(tmp.c_str(), path.c_str());
  if (!ok) {
    LOG_ERR("RSTAT", "write failed");
    return false;  // stays dirty: the next flush tries again
  }
  dirty = false;
  return true;
}

// Reads the account's file into store (a new store when it has none). A file of
// the account's legacy key ("user:<name>", before the cloud sent account ids)
// moves over. False while the card is not ready.
bool loadLocked(const std::string& key, const std::string& legacy) {
  if (!cardFree()) return false;
  loadBlocked = false;
  const char* hw = bobocloud::hardwareId();
  std::string from = pathFor(key, "bin");
  std::string fromKey = key;
  if (!bobo::storage::exists(from.c_str()) && !legacy.empty() && bobo::storage::exists(pathFor(legacy, "bin").c_str())) {
    from = pathFor(legacy, "bin");
    fromKey = legacy;
  }
  store->reset(key.c_str(), hw);
  if (!bobo::storage::exists(from.c_str())) return true;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("RSTAT", from, file)) {
    LOG_ERR("RSTAT", "cannot open %s: not counting", from.c_str());
    loadBlocked = true;
    return true;
  }
  FileSource source(file);
  bool ok = store->decode(source);
  file.close();
  ok = ok && strcmp(store->hardwareId(), hw) == 0 && fromKey == store->account();
  if (!ok) {
    // Not this account's history (or damaged): kept aside, never silently overwritten.
    const std::string bad = pathFor(fromKey, "bad");
    bobo::storage::remove(bad.c_str());
    bobo::storage::rename(from.c_str(), bad.c_str());
    LOG_ERR("RSTAT", "%s unreadable, moved to %s", from.c_str(), bad.c_str());
    store->reset(key.c_str(), hw);
    return true;
  }
  if (fromKey != key) {
    store->setAccount(key.c_str());
    loaded = true;
    accountKey = key;
    if (saveLocked()) bobo::storage::remove(from.c_str());
    LOG_INF("RSTAT", "moved the stats of %s to the account id", legacy.c_str());
  }
  return true;
}

// The account changed (sign-in, sign-out, another account): the old one's
// file is written, the new one's read. False to try again later.
bool switchAccount(const std::string& key, const std::string& legacy) {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (loaded) {
    if (!recorder.pending().empty()) {
      recorder.park(*store);  // seconds waiting for the clock stay with that account
      dirty = true;
    }
    if (dirty) saveLocked();
  }
  loaded = false;
  accountKey.clear();
  bookSlot = -1;
  dirty = false;
  ++storeGen;
  if (key.empty()) {
    LOG_INF("RSTAT", "no account: not counting");
    return true;
  }
  if (!store) {
    storeMemory = HalMemory::allocatePsram(sizeof(Store));
    if (!storeMemory) {
      LOG_ERR("RSTAT", "OOM: %u byte store", static_cast<unsigned>(sizeof(Store)));
      return true;
    }
    store = new (storeMemory.get()) Store();
  }
  if (!loadLocked(key, legacy)) return false;
  loaded = true;
  accountKey = key;
  if (openCount > 0) bookSlot = store->book(openBooks[openCount - 1].key, openBooks[openCount - 1].title);
  LOG_INF("RSTAT", "account loaded: %d books, %u s total%s", store->bookCount(),
          static_cast<unsigned>(store->totalSeconds()), loadBlocked ? " (file unreadable: not counting)" : "");
  return true;
}

void resolveAccount(const uint32_t now) {
  const uint32_t gen = bobocloud::accountGeneration();
  if (gen == accountGen) return;
  if (accountTryMs && now - accountTryMs < kAccountRetryMs) return;
  accountTryMs = now | 1;
  std::string legacy;
  const std::string key = bobocloud::accountKey(&legacy);
  if (key == accountKey && (loaded || key.empty())) {
    accountGen = gen;
    return;
  }
  if (switchAccount(key, legacy)) accountGen = gen;
}

// ---- upload -----------------------------------------------------------------

struct Batch {
  uint32_t gen = 0;
  std::vector<std::pair<int32_t, uint32_t>> days;      // day, rev
  std::vector<std::pair<std::string, uint32_t>> books;  // key, rev
};

// The next records the cloud does not have, as the request body. False when there are none.
bool buildBatch(Batch& batch, std::string& body) {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded || loadBlocked) return false;
  batch.gen = storeGen;
  JsonDocument doc(psramJson());
  doc["account"] = std::string(store->account());
  JsonArray days = doc["days"].to<JsonArray>();
  for (int i = 0; i < kDays && static_cast<int>(batch.days.size()) < kBatchDays; ++i) {
    const DayRecord& d = store->daySlot(i);
    if (!d.pending()) continue;
    int y = 0, m = 0, dd = 0;
    civilFromDays(d.day, y, m, dd);
    char date[16];
    snprintf(date, sizeof(date), "%04d-%02d-%02d", y, m, dd);
    JsonObject o = days.add<JsonObject>();
    o["date"] = std::string(date);
    o["seconds"] = d.seconds;
    o["sessions"] = d.sessions;
    JsonArray hours = o["hours"].to<JsonArray>();
    for (const uint16_t h : d.hours) hours.add(h);
    batch.days.emplace_back(d.day, d.rev);
  }
  JsonArray books = doc["books"].to<JsonArray>();
  for (int i = 0; i < kMaxBooks && static_cast<int>(batch.books.size()) < kBatchBooks; ++i) {
    const BookRecord& b = store->bookSlot(i);
    if (!b.pending() || b.seconds == 0) continue;
    JsonObject o = books.add<JsonObject>();
    o["key"] = std::string(b.key);
    o["title"] = std::string(b.title);
    o["seconds"] = b.seconds;
    if (b.lastReadAt) o["lastReadAt"] = b.lastReadAt;
    batch.books.emplace_back(b.key, b.rev);
  }
  if (batch.days.empty() && batch.books.empty()) return false;
  serializeJson(doc, body);
  return true;
}

void acknowledge(const Batch& batch) {
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded || storeGen != batch.gen) return;
  for (const auto& d : batch.days) store->markDaySynced(d.first, d.second);
  for (const auto& b : batch.books) store->markBookSynced(b.first.c_str(), b.second);
  store->setLastSyncAt(TimeUtils::getCurrentValidTimestamp());
  dirty = true;  // the main loop writes the acknowledged revs with its next flush
}

void upload() {
  bobo::net::Lease wifi;
  if (!wifi.wait(kWifiWaitMs, &syncCancel)) return;
  int sentDays = 0, sentBooks = 0;
  for (int n = 0; n < kMaxBatches && !syncCancel.load(); ++n) {
    Batch batch;
    std::string body;
    if (!buildBatch(batch, body)) break;
    JsonDocument resp(psramJson());
    const int code = bobocloud::readingStatsUpload(body, resp, &syncCancel);
    if (code == 200) {
      acknowledge(batch);
      sentDays += static_cast<int>(batch.days.size());
      sentBooks += static_cast<int>(batch.books.size());
      continue;
    }
    if (code == 400 || code == 403 || code == 409) {
      // Not this payload for this account (signed out on the web, another account): wait
      // for the account to change instead of repeating it every window.
      refusedGen.store(batch.gen);
      LOG_ERR("RSTAT", "upload refused: HTTP %d %s", code, resp["error"] | "");
    } else {
      LOG_ERR("RSTAT", "upload failed: HTTP %d", code);
    }
    break;
  }
  if (sentDays || sentBooks) LOG_INF("RSTAT", "uploaded %d days, %d books", sentDays, sentBooks);
}

void syncWorker(void*) {
  upload();
  lastSyncMs.store(bobo::time::millis() | 1);
  bobo::net::endJob();
  syncRunning.store(false);
  bobo::os::task_exit();
}

void syncTick(const uint32_t now) {
  if (syncRunning.load() || !loaded || loadBlocked) return;
  const bool wanted = syncWanted.load();
  if (!wanted) {
    const uint32_t last = lastSyncMs.load();
    if (last && now - last < kSyncGapMs) return;
    if (!bobo::net::online()) return;  // never brings the radio up itself
  }
  // The 微信读书 app has the network to itself; the upload waits until it closes.
  if (WeReadSession::active()) return;
  if (refusedGen.load() == storeGen) {
    syncWanted.store(false);
    return;
  }
  bool pending;
  {
    std::lock_guard<std::mutex> lock(stateMutex);
    pending = store->pending();
  }
  if (!pending) {
    syncWanted.store(false);
    lastSyncMs.store(now | 1);
    return;
  }
  // One background network job at a time; behind another the radio's window stays open.
  if (!bobo::net::tryJob(kSyncStack)) {
    bobo::net::keepWindow();
    return;
  }
  syncWanted.store(false);
  syncCancel.store(false);
  syncRunning.store(true);
  if (!bobo::os::spawn({"rstat", kSyncStack, 1, bobo::os::Core::Background}, syncWorker, nullptr)) {
    LOG_ERR("RSTAT", "cannot start the upload task");
    syncRunning.store(false);
    lastSyncMs.store(now | 1);
    bobo::net::endJob();
  }
}

const OpenBook* topBook() { return openCount > 0 ? &openBooks[openCount - 1] : nullptr; }

}  // namespace

// ---- reader hooks -------------------------------------------------------------

std::string bookKeyForPath(const std::string& path) {
  char key[24];
  snprintf(key, sizeof(key), "lp:%016llx", static_cast<unsigned long long>(fnv1a64(path.c_str())));
  return key;
}

std::string bookKeyForWeRead(const char* bookId) { return std::string("wr:") + (bookId ? bookId : ""); }

std::string bookKeyForApp(const std::string& appId, const std::string& key) {
  std::string full = "app:" + appId + ":" + key;
  if (full.size() < kKeyLen) return full;
  char hashed[48];
  snprintf(hashed, sizeof(hashed), "app:#%016llx:%016llx", static_cast<unsigned long long>(fnv1a64(appId.c_str())),
           static_cast<unsigned long long>(fnv1a64(key.c_str())));
  return hashed;
}

std::string appOfBookKey(const char* key, const std::string* ids, const size_t count) {
  if (!key || strncmp(key, "app:", 4) != 0) return "";
  for (size_t i = 0; i < count; ++i) {
    const std::string& id = ids[i];
    if (strncmp(key + 4, id.c_str(), id.size()) == 0 && key[4 + id.size()] == ':') return id;
    char hashed[24];
    snprintf(hashed, sizeof(hashed), "#%016llx:", static_cast<unsigned long long>(fnv1a64(id.c_str())));
    if (strncmp(key + 4, hashed, strlen(hashed)) == 0) return id;
  }
  return "";
}

void openBook(const char* key, const char* title) {
  if (!key || !key[0]) return;
  std::lock_guard<std::mutex> lock(stateMutex);
  if (openCount == kMaxOpenBooks) {
    std::move(openBooks + 1, openBooks + kMaxOpenBooks, openBooks);
    --openCount;
  }
  OpenBook& b = openBooks[openCount++];
  copyUtf8(b.key, sizeof(b.key), key);
  copyUtf8(b.title, sizeof(b.title), title);
  recorder.openSession();
  bookSlot = loaded ? store->book(b.key, b.title) : -1;
}

void notePage() { pageEvent.store(true); }

void closeBook(const char* key) {
  std::lock_guard<std::mutex> lock(stateMutex);
  for (int i = openCount - 1; i >= 0; --i) {
    if (strncmp(openBooks[i].key, key ? key : "", kKeyLen) != 0) continue;
    std::move(openBooks + i + 1, openBooks + openCount, openBooks + i);
    --openCount;
    break;
  }
  const OpenBook* top = topBook();
  bookSlot = loaded && top ? store->book(top->key, top->title) : -1;
  if (loaded && dirty) saveLocked();
}

// ---- main loop ----------------------------------------------------------------

void tick(const bool visible, const bool input) {
  const uint32_t now = bobo::time::millis();
  resolveAccount(now);
  const bool page = pageEvent.exchange(false);
  const uint32_t seconds = activityClock.tick(now, visible && openCount > 0, page || input);
  if (loaded && !loadBlocked) {
    std::lock_guard<std::mutex> lock(stateMutex);
    if (seconds) {
      dirty |= recorder.credit(*store, bookSlot, seconds, now, TimeUtils::getCurrentValidTimestamp(), &localTime);
    } else if ((!recorder.pending().empty() || store->held()) && now - lastSettleMs >= kSettleMs) {
      lastSettleMs = now;
      dirty |= recorder.settle(*store, now, TimeUtils::getCurrentValidTimestamp(), &localTime);
    }
    if (dirty && (!lastWriteMs || now - lastWriteMs >= kFlushMs)) saveLocked();
  }
  syncTick(now);
}

void beforeSleep() {
  syncCancel.store(true);  // the radio goes down next
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded || loadBlocked) return;
  dirty |= recorder.settle(*store, bobo::time::millis(), TimeUtils::getCurrentValidTimestamp(), &localTime);
  if (!recorder.pending().empty()) {
    recorder.park(*store);
    dirty = true;
  }
  if (dirty) saveLocked();
}

// ---- cloud --------------------------------------------------------------------

void onCheckin() { syncWanted.store(true); }

bool syncing() { return syncRunning.load(); }

// ---- what the pages show ------------------------------------------------------

int32_t today() {
  const uint32_t now = TimeUtils::getCurrentValidTimestamp();
  int32_t day = kNoDay;
  int hour = 0;
  return now && localTime(now, day, hour) ? day : kNoDay;
}

uint32_t daySeconds(const int32_t day) {
  resolveAccount(bobo::time::millis());
  std::lock_guard<std::mutex> lock(stateMutex);
  return loaded ? store->daySeconds(day) : 0;
}

bool daySecondsForOwner(const std::string& ownerId, const int32_t day, uint32_t& out) {
  out = 0;
  if (ownerId.empty() || day == kNoDay) return false;
  const std::string expected = "id:" + ownerId;
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded || loadBlocked || !store || accountKey != expected || expected != store->account()) return false;
  out = store->daySeconds(day);
  return true;
}

bool dayProfileForOwner(const std::string& ownerId, const int32_t day, uint32_t& seconds, uint32_t& nightSeconds) {
  seconds = nightSeconds = 0;
  if (ownerId.empty() || day == kNoDay) return false;
  const std::string expected = "id:" + ownerId;
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded || loadBlocked || !store || accountKey != expected || expected != store->account()) return false;
  if (const DayRecord* d = store->findDay(day)) {
    seconds = d->seconds;
    for (int hour : {22, 23, 0, 1, 2, 3, 4}) nightSeconds += d->hours[hour];
  }
  return true;
}

Summary summary() {
  resolveAccount(bobo::time::millis());
  Summary s;
  const int32_t day = today();
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded) return s;
  s.signedIn = true;
  s.clockValid = day != kNoDay;
  s.total = store->totalSeconds();
  s.bestStreak = store->bestStreak();
  if (s.clockValid) {
    s.today = store->daySeconds(day);
    s.week = store->rangeSeconds(day - weekdayMon0(day), day);
    s.streak = store->currentStreak(day);
    s.bestStreak = std::max(s.bestStreak, s.streak);
  }
  return s;
}

bool detail(Detail& out) {
  static_cast<Summary&>(out) = summary();
  out.todayDay = kNoDay;
  std::fill(std::begin(out.days), std::end(out.days), 0);
  std::fill(std::begin(out.hours), std::end(out.hours), 0);
  out.activeDays = 0;
  out.lastSyncAt = 0;
  out.syncPending = false;
  out.bookCount = 0;
  if (!out.signedIn) return false;
  const int32_t day = today();
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded) return false;
  out.lastSyncAt = store->lastSyncAt();
  out.syncPending = store->pending();
  out.todayDay = day;
  if (day != kNoDay) {
    for (int i = 0; i < kChartDays; ++i) {
      const DayRecord* d = store->findDay(day - (kChartDays - 1) + i);
      if (!d) continue;
      out.days[i] = d->seconds;
      if (d->seconds >= kStreakSeconds) ++out.activeDays;
      for (int h = 0; h < 24; ++h) out.hours[h] += d->hours[h];
    }
  }
  std::vector<std::pair<uint32_t, int>> order;
  order.reserve(kMaxBooks);
  for (int i = 0; i < kMaxBooks; ++i) {
    const BookRecord& b = store->bookSlot(i);
    if (b.used() && b.seconds > 0) order.emplace_back(b.seconds, i);
  }
  std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  out.bookCount = static_cast<int>(order.size());
  for (int i = 0; i < kTopBooks; ++i) {
    BookRow& row = out.books[i];
    if (i >= out.bookCount) {
      row = BookRow{};
      continue;
    }
    const BookRecord& b = store->bookSlot(order[i].second);
    memcpy(row.key, b.key, sizeof(row.key));
    memcpy(row.title, b.title, sizeof(row.title));
    row.seconds = b.seconds;
    row.lastReadAt = b.lastReadAt;
  }
  return true;
}

void habitWindow(HabitWindow& out, int windowDays) {
  out = HabitWindow{};
  windowDays = std::clamp(windowDays, 1, kDays);
  resolveAccount(bobo::time::millis());
  const int32_t day = today();
  std::lock_guard<std::mutex> lock(stateMutex);
  if (!loaded) return;
  out.account = accountKey;
  out.readable = !loadBlocked;
  out.today = day;
  out.clockValid = day != kNoDay;
  if (!out.readable || !out.clockValid) return;
  out.todaySeconds = store->daySeconds(day);
  out.weekSeconds = store->rangeSeconds(day - weekdayMon0(day), day);
  out.streak = store->currentStreak(day);
  for (int i = 0; i < kDays; ++i) {
    const DayRecord& d = store->daySlot(i);
    if (!d.used() || d.seconds == 0 || d.day > day) continue;
    if (out.oldestDay == kNoDay || d.day < out.oldestDay) out.oldestDay = d.day;
    if (d.day <= day - windowDays) continue;
    if (d.seconds >= kStreakSeconds) ++out.activeDays;
    out.windowSeconds += d.seconds;
    for (int h = 0; h < 24; ++h) out.hours[h] += d.hours[h];
  }
}

std::string durationShort(const uint32_t seconds) {
  const unsigned minutes = seconds / 60;
  char text[32];
  if (minutes < 60)
    snprintf(text, sizeof(text), "%u %s", minutes, tr(STR_ME_UNIT_MINUTES));
  else if (minutes < 600)
    snprintf(text, sizeof(text), "%u.%u %s", minutes / 60, (minutes % 60) / 6, tr(STR_ME_UNIT_HOURS));
  else
    snprintf(text, sizeof(text), "%u %s", minutes / 60, tr(STR_ME_UNIT_HOURS));
  return text;
}

std::string durationLong(const uint32_t seconds) {
  const unsigned minutes = seconds / 60;
  char text[40];
  if (minutes < 60)
    snprintf(text, sizeof(text), "%u %s", minutes, tr(STR_ME_UNIT_MINUTES));
  else if (minutes % 60 == 0)
    snprintf(text, sizeof(text), "%u %s", minutes / 60, tr(STR_ME_UNIT_HOURS));
  else
    snprintf(text, sizeof(text), tr(STR_RSTAT_HM_FMT), minutes / 60, minutes % 60);
  return text;
}

}  // namespace readingstats
