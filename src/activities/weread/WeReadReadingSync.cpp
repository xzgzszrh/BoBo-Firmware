#include "WeReadReadingSync.h"
#include "apps/WeReadInstall.h"
#include <bobo/time.h>
#include <HalClock.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <TrustedTime.h>
#include <WeReadPrivateCache.h>
#include <WeReadStore.h>
#include <bobo/net_wifi.h>

#include <atomic>
#include <ctime>
#include <mutex>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "WeReadBackground.h"
#include "WeReadCommunityText.h"
#include "WeReadCompatibilitySync.h"
#include "WeReadNativeRead.h"
#include "WeReadReadingTimePolicy.h"
#include "activities/reader/WeReadStreamer.h"
#include <bobo/os.h>
#include <bobo/sys.h>
namespace WeReadReadingSync {
namespace {
std::mutex mutex;
Ledger current;
Ledger slots[2];  // Serialized SD scratch, avoids two full records on task stacks.
LedgerV1 legacy;  // Same, for upgrading a v1 slot.
ReadingClock clock;
bool open = false, ready = false, dirty = false;
// Open-book state that is not persisted: a move since begin(), the landing of
// an adopted cloud position still to come, and when the last move happened
// (millis) so a later server-clock calibration can time it.
bool moved = false, rebaseline = false;
uint32_t changeMillis = 0;
struct Offer {
  bool ready = false;
  CloudMark mark;
  reading::SyncVerdict verdict = reading::SyncVerdict::InSync;
};
Offer offer;
uint32_t lastSave = 0;
std::atomic<uint32_t> lastAttempt{0};
std::atomic<bool> urgent{false};
std::atomic<bool> closing{false};
std::atomic<bool> checkOpen{false};
// The open-book check started once already: retries wait like an urgent sync.
std::atomic<bool> checkTried{false};
std::atomic<Status> state{Status::Idle};
std::atomic<uint32_t> secondsPending{0}, booksPending{0}, positionsPending{0};
std::atomic<bool> readingBook{false};
// beforeSleep() started an upload that finishBeforeSleep() waits for.
std::atomic<bool> sleepUpload{false};
// The closing sync (the app closed) started and has not ended; closingAt: when
// it was asked for (dropped when it cannot start within kClosingStartMs).
std::atomic<bool> closingRun{false};
std::atomic<uint32_t> closingAt{0};
constexpr uint32_t kClosingStartMs = 20000;
// The last chapter change (urgent): its upload waits kReaderFirstMs for the layout.
std::atomic<uint32_t> urgentAt{0};
constexpr uint32_t kReaderFirstMs = 5000;

uint32_t epoch() {
  std::tm local{};
  if (halClock.localTime(local)) {
    const time_t rtc = mktime(&local);
    if (rtc >= 1704067200 && rtc <= UINT32_MAX) return static_cast<uint32_t>(rtc);
  }
  const time_t now = time(nullptr);
  return now >= 1704067200 && now <= UINT32_MAX ? static_cast<uint32_t>(now) : 0;
}
// A position change counts as unsent work; a held cloud position supersedes it.
bool countsPosition(const Ledger& value) { return pendingPosition(value) && !hasMark(value.held); }
bool countsBook(const Ledger& value) {
  return countsPosition(value) || value.seconds > value.acknowledgedSeconds || value.inFlight;
}
// Keeps the pending counters in step with one record changing in place.
struct Counted {
  bool position, book;
  explicit Counted(const Ledger& value) : position(countsPosition(value)), book(countsBook(value)) {}
};
void recount(const Counted& before, const Ledger& after) {
  const auto step = [](std::atomic<uint32_t>& counter, const bool was, const bool is) {
    if (was && !is && counter.load()) counter.fetch_sub(1);
    if (!was && is) counter.fetch_add(1);
  };
  step(positionsPending, before.position, countsPosition(after));
  step(booksPending, before.book, countsBook(after));
}
std::string directory(const char* owner) { return std::string(BOBO_SD_WEREAD_DIR "/reading/") + owner; }
std::string path(const char* owner, const char* book, int slot) {
  return directory(owner) + "/" + book + (slot ? ".1" : ".0");
}
bool readSlot(const char* owner, const char* book, int slot) {
  slots[slot] = {};
  const auto filePath = path(owner, book, slot);
  if (!bobo::storage::exists(filePath.c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("RDSYNC", filePath, file)) return false;
  const size_t size = file.size();
  bool ok = false;
  if (size == sizeof(Ledger))
    ok = file.read(reinterpret_cast<uint8_t*>(&slots[slot]), sizeof(Ledger)) == sizeof(Ledger) && valid(slots[slot]);
  else if (size == sizeof(LedgerV1))
    ok = file.read(reinterpret_cast<uint8_t*>(&legacy), sizeof(legacy)) == sizeof(legacy) &&
         upgrade(legacy, slots[slot]);
  return ok && !strcmp(slots[slot].owner, owner) && !strcmp(slots[slot].book, book);
}
bool read(const char* owner, const char* book, Ledger& out) {
  if (!WeReadCommunity::validBookId(owner) || !WeReadCommunity::validBookId(book)) return false;
  const bool a = readSlot(owner, book, 0), b = readSlot(owner, book, 1);
  if (!a && !b) return false;
  out = slots[b && (!a || slots[1].generation > slots[0].generation) ? 1 : 0];
  return true;
}
bool write(Ledger& value) {
  if (!WeReadCommunity::validBookId(value.owner) || !WeReadCommunity::validBookId(value.book)) return false;
  const bool a = readSlot(value.owner, value.book, 0), b = readSlot(value.owner, value.book, 1);
  const int slot = !a ? 0 : !b ? 1 : slots[0].generation <= slots[1].generation ? 0 : 1;
  value.generation = std::max(a ? slots[0].generation : 0U, b ? slots[1].generation : 0U) + 1;
  value.magic = kLedgerMagic;
  value.checksum = checksum(value);
  if (!bobo::storage::ensureDirectoryExists(directory(value.owner).c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("RDSYNC", path(value.owner, value.book, slot), file) ||
      file.write(&value, sizeof(value)) != sizeof(value))
    return false;
  file.flush();
  return true;
}
bool flushLocked() {
  if (!dirty) return true;
  if (!write(current)) {
    state.store(Status::StorageError);
    return false;
  }
  dirty = false;
  lastSave = bobo::time::millis();
  return true;
}
bool sameCurrent(const Ledger& record) {
  return open && !strcmp(current.owner, record.owner) && !strcmp(current.book, record.book);
}
void setFailure(WeReadNativeRead::Result result) {
  state.store(result == WeReadNativeRead::Result::Authentication ? Status::LoginRequired
              : result == WeReadNativeRead::Result::Network      ? Status::NetworkError
                                                                 : Status::Unsupported);
}
CloudMark markOf(const WeReadNativeRead::Remote& remote) {
  return {remote.position.chapterUid, remote.position.chapterIndex, remote.position.chapterOffset,
          std::min<uint32_t>(100, remote.position.percent), remote.updatedAt};
}
// Times a move made before the server clock was known, once it is (same boot).
void backfillChangeTimeLocked(Ledger& record) {
  if (!sameCurrent(record) || current.localChangedAt || !changeMillis || !pendingPosition(current)) return;
  const uint32_t now = WeReadStore::serverNow();
  if (!now) return;
  current.localChangedAt = now - (bobo::time::millis() - changeMillis) / 1000;
  record.localChangedAt = current.localChangedAt;
  dirty = true;
}
bool positionFor(const Ledger& record, WeReadNativeRead::Position& out) {
  const auto dir = WeReadStore::bookDirectory(record.book);
  bobo::storage::File toc;
  uint32_t count = 0;
  auto entry = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!entry || !WeReadStore::openToc(WeReadStore::tocPath(record.book), toc, count)) return false;
  uint32_t index = record.position.spine;
  if (WeReadStore::legacyPackagedBook(dir) && index > 0) {
    bool found = false;
    for (uint32_t i = 0; i < count; ++i)
      if (WeReadStore::readTocRecord(toc, i, *entry) && entry->chapterIdx == index) {
        index = i;
        found = true;
        break;
      }
    if (!found) return false;
  } else if (!WeReadStore::readTocRecord(toc, index, *entry))
    return false;
  out.chapterUid = strtoul(entry->chapterUid, nullptr, 10);
  out.chapterIndex = entry->chapterIdx;
  out.percent = record.position.percent;
  float fraction = 0;
  uint32_t textOffset = 0;
  if (WeReadStore::mapVisibleOffsetToChapter(WeReadStore::tocPath(record.book), index, record.position.visibleOffset,
                                             *entry, textOffset, fraction))
    out.percent = static_cast<uint32_t>(std::clamp(fraction, 0.0f, 1.0f) * 100.0f);
  const auto sourcePath =
      WeReadStore::nativeSourceChapterPath(dir, WeReadStore::sourceChapterIndex(dir, index, *entry));
  WeReadPrivateCache::Reader source;
  if (!source.open(sourcePath)) return false;
  WeReadCommunity::HighlightPage empty;
  auto parser = makeUniqueNoThrow<WeReadCommunity::NativeRangeText>(empty, record.position.visibleOffset);
  if (!parser) return false;
  uint8_t bytes[192];
  while (source.available()) {
    const int got = source.read(bytes, sizeof(bytes));
    if (got <= 0) return false;
    parser->feed(bytes, got);
    if (parser->offset(out.chapterOffset)) return out.chapterUid != 0;
  }
  return record.position.visibleOffset == 0 && out.chapterUid != 0;
}
void logWaits(const Ledger& record) {
  LOG_INF("RDSYNC", "Waits: book=%s, the text of chapter %u is not on the card", record.book, record.position.spine);
}
// The record's position can be placed in the cloud's offsets now: that takes
// its chapter's text on the card (a streamed chapter may have been evicted).
// One that cannot waits until its book is read there again; the run goes on
// with the other books and does not count it as a failure.
bool placeable(const Ledger& record) {
  const bool needed = WeReadReadingTimePolicy::transportAvailable() ? !record.inFlight : countsPosition(record);
  WeReadNativeRead::Position unused;
  if (!needed || positionFor(record, unused)) return true;
  logWaits(record);
  return false;
}
// Loads `snapshot`'s record (the live one when it is the open book), applies
// `change`, and persists it.
template <typename Change>
bool updateRecord(const Ledger& snapshot, Change change) {
  std::lock_guard<std::mutex> lock(mutex);
  auto value = makeUniqueNoThrow<Ledger>();
  if (!value) return false;
  if (sameCurrent(snapshot))
    *value = current;
  else if (!read(snapshot.owner, snapshot.book, *value))
    return false;
  const Counted before(*value);
  if (!change(*value)) return false;
  if (!write(*value)) {
    state.store(Status::StorageError);
    return false;
  }
  recount(before, *value);
  if (sameCurrent(snapshot)) {
    current = *value;
    dirty = false;
  }
  return true;
}
bool commitFlight(const Ledger& snapshot, bool accepted) {
  return updateRecord(snapshot, [&](Ledger& value) {
    if (accepted) {
      if (!value.inFlight || value.flightAt != snapshot.flightAt || value.flightSeconds != snapshot.flightSeconds)
        return false;
      acknowledge(value, snapshot.flightSeconds, snapshot.flightPositionSequence);
    } else {
      value.inFlight = 1;
      value.flightSeconds = snapshot.flightSeconds;
      value.flightBaseline = snapshot.flightBaseline;
      value.flightAt = snapshot.flightAt;
      value.flightPositionSequence = snapshot.flightPositionSequence;
      value.flightChapter = snapshot.flightChapter;
      value.flightChapterIndex = snapshot.flightChapterIndex;
      value.flightOffset = snapshot.flightOffset;
      value.flightPercent = snapshot.flightPercent;
    }
    return true;
  });
}
bool abandonFlight(const Ledger& snapshot) {
  return updateRecord(snapshot, [&](Ledger& value) {
    if (value.flightAt != snapshot.flightAt || value.flightSeconds != snapshot.flightSeconds) return false;
    value.inFlight = value.flightSeconds = 0;
    return true;
  });
}
// The record and the cloud agree (or the cloud took this device's position):
// the local moves up to `snapshot` are acknowledged and `cloud` is what was seen.
bool commitReconciled(const Ledger& snapshot, const CloudMark& cloud) {
  return updateRecord(snapshot, [&](Ledger& value) {
    acknowledgePosition(value, snapshot.positionSequence);
    value.seen = cloud;
    value.held = {};
    return true;
  });
}
// The cloud won: keep its position for the reader and upload nothing.
bool commitHeld(const Ledger& snapshot, const CloudMark& cloud) {
  return updateRecord(snapshot, [&](Ledger& value) {
    value.held = cloud;
    return true;
  });
}
void postOffer(const Ledger& record, const CloudMark& cloud, const reading::SyncVerdict verdict) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!sameCurrent(record)) return;
  offer.ready = true;
  offer.mark = cloud;
  offer.verdict = verdict;
}
bool uploadPosition(const Ledger& record, const WeReadNativeRead::Position& position,
                    const std::atomic<bool>* cancelled) {
  if (cancelled && cancelled->load()) return false;
  const auto sent = WeReadCompatibilitySync::report(record.book, position, 0, record.owner, cancelled);
  if (sent.result != WeReadNativeRead::Result::Ok) {
    setFailure(sent.result);
    return false;
  }
  WeReadNativeRead::Remote checked;
  const auto result = WeReadNativeRead::fetch(record.book, checked, record.owner);
  if (result != WeReadNativeRead::Result::Ok || checked.position.chapterUid != position.chapterUid ||
      checked.position.chapterOffset != position.chapterOffset) {
    state.store(Status::VerificationPending);
    return false;
  }
  LOG_INF("RDSYNC", "Position verified: book=%s chapter=%u offset=%u updated=%u; duration retained locally",
          record.book, position.chapterUid, position.chapterOffset, checked.updatedAt);
  return commitReconciled(record, markOf(checked));
}
// Position-only sync of one record: decides which side wins and acts on it.
// An older position never goes up over a newer cloud one; a newer cloud one is
// held for the reader instead of being dropped.
bool reconcile(const Ledger& snapshot, const WeReadNativeRead::Remote& remote, const std::atomic<bool>* cancelled) {
  auto record = makeUniqueNoThrow<Ledger>();
  if (!record) return false;
  *record = snapshot;
  {
    std::lock_guard<std::mutex> lock(mutex);
    backfillChangeTimeLocked(*record);
  }
  const CloudMark cloud = markOf(remote);
  WeReadNativeRead::Position local;
  const bool mapped = positionFor(*record, local);
  if (!mapped && countsPosition(*record)) {
    logWaits(*record);  // waits for its chapter's text, not a failed sync
    return true;
  }
  const auto verdict = verdictFor(*record, cloud, mapped, local.chapterUid, local.chapterOffset);
  LOG_INF("RDSYNC", "Reconcile book=%s verdict=%u local=%u/%u moved=%u at=%u cloud=%u/%u updated=%u seen=%u",
          record->book, unsigned(verdict), local.chapterUid, local.chapterOffset, unsigned(pendingPosition(*record)),
          record->localChangedAt, cloud.chapterUid, cloud.chapterOffset, cloud.updatedAt, record->seen.updatedAt);
  switch (verdict) {
    case reading::SyncVerdict::InSync:
      return commitReconciled(*record, cloud);
    case reading::SyncVerdict::UploadLocal:
      if (!mapped) {
        logWaits(*record);
        return true;
      }
      return uploadPosition(*record, local, cancelled);
    case reading::SyncVerdict::CloudNewer:
    case reading::SyncVerdict::Unclear:
      if (!commitHeld(*record, cloud)) return false;
      postOffer(*record, cloud, verdict);
      return true;
  }
  return false;
}
bool syncOne(Ledger& record, const std::atomic<bool>* cancelled, uint32_t limit = 300) {
  if (cancelled && cancelled->load()) return false;
  WeReadNativeRead::Remote remote;
  auto result = WeReadNativeRead::fetch(record.book, remote, record.owner);
  if (result != WeReadNativeRead::Result::Ok) {
    setFailure(result);
    return false;
  }
  // Position-only work must not acknowledge uncertain duration reports.
  if (!WeReadReadingTimePolicy::transportAvailable()) return reconcile(record, remote, cancelled);
  if (record.inFlight) {
    const bool timeMatched = remote.readingSeconds >= record.flightBaseline + record.flightSeconds;
    const bool positionMatched =
        remote.position.chapterUid == record.flightChapter && remote.position.chapterOffset == record.flightOffset;
    if (timeMatched && (record.flightSeconds || positionMatched)) return commitFlight(record, true);
    // Keep an uncertain report durable. Reconcile before a retry, never
    // immediately repeat a request whose response may have been lost.
    state.store(Status::VerificationPending);
    return false;
  } else {
    const WeReadNativeRead::Remote latest = remote;
    if (!positionFor(record, remote.position)) {
      state.store(Status::Unsupported);
      return false;
    }
    record.flightSeconds = std::min<uint32_t>(limit, record.seconds - record.acknowledgedSeconds);
    if (!WeReadReadingTimePolicy::allowsReport(record.flightSeconds)) {
      state.store(Status::Unsupported);
      return false;
    }
    // An older offline position must not replace a newer position from another device.
    if (cloudMoved(record.seen, markOf(latest)) &&
        (!record.localChangedAt || latest.updatedAt > record.localChangedAt))
      remote.position = latest.position;
    record.flightBaseline = latest.readingSeconds;
    LOG_INF("RDSYNC", "Preparing recorded time: book=%s seconds=%u baseline=%u", record.book, record.flightSeconds,
            record.flightBaseline);
    record.flightAt = epoch();
    record.flightPositionSequence = record.positionSequence;
    record.flightChapter = remote.position.chapterUid;
    record.flightChapterIndex = remote.position.chapterIndex;
    record.flightOffset = remote.position.chapterOffset;
    record.flightPercent = remote.position.percent;
    if (!commitFlight(record, false)) return false;
    record.inFlight = 1;
  }
  const WeReadNativeRead::Position position{record.flightChapter, record.flightChapterIndex, record.flightOffset,
                                            record.flightPercent};
  if (cancelled && cancelled->load()) {
    abandonFlight(record);
    return false;
  }
  const auto sent =
      WeReadCompatibilitySync::report(record.book, position, record.flightSeconds, record.owner, cancelled);
  if (sent.result != WeReadNativeRead::Result::Ok) {
    if (!sent.mayHaveApplied && !abandonFlight(record)) {
      state.store(Status::StorageError);
      return false;
    }
    setFailure(sent.result);
    return false;
  }
  result = WeReadNativeRead::fetch(record.book, remote, record.owner);
  if (result != WeReadNativeRead::Result::Ok) {
    state.store(Status::VerificationPending);
    return false;
  }
  const bool verified = remote.readingSeconds >= record.flightBaseline + record.flightSeconds &&
                        (record.flightSeconds || (remote.position.chapterUid == record.flightChapter &&
                                                  remote.position.chapterOffset == record.flightOffset));
  if (!verified) {
    state.store(Status::VerificationPending);
    return false;
  }
  LOG_INF("RDSYNC", "Verified reading record: book=%s seconds=%u", record.book, record.flightSeconds);
  return commitFlight(record, true);
}
// The open book against the cloud, whether or not it has unsent moves.
bool reconcileOpen(const std::atomic<bool>* cancelled, char* handled, size_t handledSize) {
  auto record = makeUniqueNoThrow<Ledger>();
  if (!record) return false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!open) return true;
    flushLocked();
    *record = current;
  }
  snprintf(handled, handledSize, "%s", record->book);
  WeReadNativeRead::Remote remote;
  const auto result = WeReadNativeRead::fetch(record->book, remote, record->owner);
  if (result != WeReadNativeRead::Result::Ok) {
    setFailure(result);
    return false;
  }
  return reconcile(*record, remote, cancelled);
}
}  // namespace

bool cloudMoved(const CloudMark& seen, const CloudMark& cloud) {
  if (!hasMark(seen)) return true;
  if (cloud.updatedAt && seen.updatedAt) return cloud.updatedAt != seen.updatedAt;
  return cloud.chapterUid != seen.chapterUid ||
         !reading::nearOffset(cloud.chapterOffset, seen.chapterOffset, reading::kSameNativeOffset);
}

bool offerable(const CloudMark& cloud) { return cloud.chapterUid && (cloud.percent > 0 || cloud.chapterOffset > 0); }

reading::SyncVerdict verdictFor(const Ledger& record, const CloudMark& cloud, const bool localMapped,
                                const uint32_t localChapter, const uint32_t localOffset) {
  reading::SyncFacts facts;
  facts.localMoved = pendingPosition(record);
  facts.localMovedAt = record.localChangedAt;
  // No reading recorded in the cloud: nothing there to win.
  facts.cloudMoved = offerable(cloud) && cloudMoved(record.seen, cloud);
  facts.cloudUpdatedAt = cloud.updatedAt;
  facts.samePosition = localMapped && cloud.chapterUid == localChapter &&
                       reading::nearOffset(cloud.chapterOffset, localOffset, reading::kSameNativeOffset);
  return reading::decideSync(facts);
}

void begin(const char* bookId) {
  if (!weread::installed()) return;
  std::lock_guard<std::mutex> lock(mutex);
  open = ready = false;
  moved = rebaseline = false;
  changeMillis = 0;
  offer = {};
  readingBook = false;
  if (!flushLocked()) return;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  if (!session || !WeReadStore::loadSession(*session) || !WeReadCommunity::validBookId(bookId) ||
      !WeReadCommunity::validBookId(session->vid))
    return;
  if (!read(session->vid, bookId, current)) {
    if (bobo::storage::exists(path(session->vid, bookId, 0).c_str()) ||
        bobo::storage::exists(path(session->vid, bookId, 1).c_str())) {
      state.store(Status::StorageError);
      LOG_ERR("RDSYNC", "Both reading records are invalid; preserving files");
      return;
    }
    current = {};
    strcpy(current.owner, session->vid);
    strcpy(current.book, bookId);
  }
  // A cloud position held by an earlier sync is applied at this open.
  if (hasMark(current.held)) {
    offer.ready = true;
    offer.mark = current.held;
    offer.verdict = reading::SyncVerdict::CloudNewer;
  }
  clock.reset(bobo::time::millis());
  open = true;
  readingBook = true;
  lastSave = bobo::time::millis();
  dirty = false;
}
void notePosition(uint32_t spine, uint32_t visibleOffset, uint32_t percent) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!open) return;
  percent = std::min<uint32_t>(100, percent);
  const bool samePlace = current.position.spine == spine && current.position.visibleOffset == visibleOffset;
  // Where the book opened, or where an adopted cloud position landed: the
  // record follows the page without counting a move.
  if (!ready || rebaseline) {
    ready = true;
    rebaseline = false;
    if (!samePlace || current.position.percent != percent) {
      current.position = {spine, visibleOffset, percent};
      dirty = true;
    }
    return;
  }
  if (samePlace) return;
  const Counted before(current);
  if (current.position.spine != spine) {
    urgent.store(true);
    urgentAt.store(bobo::time::millis());
  }
  current.position = {spine, visibleOffset, percent};
  current.lastReadAt = epoch();
  current.localChangedAt = WeReadStore::serverNow();
  changeMillis = bobo::time::millis();
  // The reader is the authority now; the next sync decides afresh.
  current.held = {};
  ++current.positionSequence;
  moved = true;
  dirty = true;
  recount(before, current);
}
void end() {
  std::lock_guard<std::mutex> lock(mutex);
  flushLocked();
  if (open && pending(current)) urgent.store(true);
  open = ready = false;
  moved = rebaseline = false;
  offer = {};
  readingBook = false;
  checkOpen.store(false);
}
void flush() {
  std::lock_guard<std::mutex> lock(mutex);
  flushLocked();
}
void tick(bool textVisible, bool interaction, bool allowAutomatic) {
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (open) {
      const auto seconds = clock.tick(bobo::time::millis(), textVisible && ready, interaction);
      if (seconds) {
        if (!countsBook(current)) booksPending.fetch_add(1);
        current.seconds += seconds;
        current.lastReadAt = epoch();
        dirty = true;
        secondsPending.fetch_add(seconds);
        if (state.load() == Status::Idle || state.load() == Status::Synced) state.store(Status::Pending);
      }
      if (dirty && (!textVisible || bobo::time::millis() - lastSave >= 30000)) flushLocked();
    }
  }
  // Events only, no timer (and so never the radio woken to poll): the open
  // book's cloud check, an upload after a chapter change or on leaving the book
  // or the app (urgent, at most every 30 s), and the lock (beforeSleep). A
  // failed upload waits for the next of these.
  const bool check = checkOpen.load() && readingBook.load();
  const bool work = check || positionsPending.load() ||
                    (WeReadReadingTimePolicy::transportAvailable() && secondsPending.load());
  const bool enabled = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE && SETTINGS.wereadAutoSync;
  if (closing.load() && (!work || !enabled || state.load() == Status::LoginRequired)) closing.store(false);
  // net keeps the radio up for the closing sync (closingPending): one that cannot
  // start soon waits for the next event instead.
  if (closing.load() && bobo::time::millis() - closingAt.load() >= kClosingStartMs) {
    closing.store(false);
    LOG_INF("RDSYNC", "Closing sync dropped: could not start (internal free %u)",
            static_cast<unsigned>(bobo::sys::free_heap()));
  }
  if (closingRun.load() && !WeReadBackground::instance().busy()) closingRun.store(false);
  const bool closingNow = closing.load();
  // Reader first: a chapter change's upload waits until the reader laid the new
  // chapter out (its TLS job and 12 KB stack would take the RAM the layout needs).
  const bool settled = bobo::time::millis() - urgentAt.load() >= kReaderFirstMs;
  const bool due = closingNow || (check && !checkTried.load()) ||
                   (((urgent.load() && settled) || check) && bobo::time::millis() - lastAttempt >= 30000);
  // The job's TLS takes about 30 KB of internal RAM and bringing the radio up
  // about 25 KB more: with Wi-Fi already up (50-66 KB free) the smaller margin
  // lets the sync run on the radio that is up instead of after it went down.
  const uint32_t needFree = bobo::net::online() ? 40 * 1024 : 64 * 1024;
  if ((allowAutomatic || closingNow) && !WeReadStreamer::networkBusy() && state.load() != Status::LoginRequired &&
      work && enabled && due && !WeReadBackground::instance().busy() && bobo::sys::free_heap() > needFree &&
      bobo::sys::max_alloc_heap() > 16 * 1024) {
    if (WeReadBackground::instance().start(WeReadBackground::Job::ReadingSync)) {
      if (check) checkTried.store(true);
      if (closingNow) closingRun.store(true);
      lastAttempt = bobo::time::millis();
      urgent.store(false);
      closing.store(false);
    }
  }
}
void requestClosingSync() {
  if (!weread::installed()) return;
  closingAt.store(bobo::time::millis());
  closing.store(true);
}
bool closingPending() { return closing.load() || closingRun.load(); }
namespace {
// The open book at the lock (beforeSleep) for finishBeforeSleep(), and whether
// beforeSleep() started its upload itself (else it waits for a running job).
char sleepBook[64] = {};
std::atomic<bool> sleepStarted{false};
// The book still has a position (or time) to send.
bool unsent(const char* bookId) {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session)) return false;
  std::lock_guard<std::mutex> lock(mutex);
  return read(session->vid, bookId, *record) && uploadable(*record, WeReadReadingTimePolicy::transportAvailable());
}
}  // namespace
void beforeSleep() {
  char book[64] = {};
  {
    std::lock_guard<std::mutex> lock(mutex);
    flushLocked();
    if (!open || !pendingPosition(current) || hasMark(current.held)) return;
    snprintf(book, sizeof(book), "%s", current.book);
  }
  // The job's lease brings the radio up when it is down (net); not without a saved
  // network, outside online mode or while net has paused the search.
  if (!SETTINGS.wereadAutoSync || !bobo::net::backgroundAllowed() || state.load() == Status::LoginRequired)
    return;
  auto& worker = WeReadBackground::instance();
  snprintf(sleepBook, sizeof(sleepBook), "%s", book);
  // A job already running (a chapter change's sync) may carry this position: the
  // lock waits for it and then sends what is still unsent (finishBeforeSleep).
  const bool running = worker.busy();
  if (!running && !worker.start(WeReadBackground::Job::ReadingSync, book)) return;
  // net: only the loop task changes the radio, and it is busy locking from here on: start
  // the join now; the job's lease waits for it.
  bobo::net::request();
  sleepUpload.store(true);
  sleepStarted.store(!running);
  lastAttempt = bobo::time::millis();
  urgent.store(false);
  if (running)
    LOG_INF("RDSYNC", "Sleep: book=%s waits for the running job", book);
  else
    LOG_INF("RDSYNC", "Sleep: uploading the position of book=%s", book);
}
void finishBeforeSleep(uint32_t budgetMs) {
  if (!sleepUpload.exchange(false)) return;
  auto& worker = WeReadBackground::instance();
  const uint32_t began = bobo::time::millis();
  bool started = sleepStarted.exchange(false);
  while (bobo::time::millis() - began < budgetMs) {
    if (worker.busy()) {
      bobo::os::sleep_ms(50);
      continue;
    }
    // The job that was running at the lock may have read the book before its last
    // page: send what is still unsent, once (the radio join from here, as above).
    if (started || !unsent(sleepBook) || !worker.start(WeReadBackground::Job::ReadingSync, sleepBook)) break;
    bobo::net::request();
    started = true;
  }
  if (worker.busy()) worker.cancelNetwork();
  LOG_INF("RDSYNC", "Sleep: position upload %s after %lu ms", worker.busy() ? "cut short" : "done",
          bobo::time::millis() - began);
}
bool uploadBook(const char* bookId, const std::atomic<bool>* cancelled) {
  if (!weread::installed()) return false;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session)) return false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    flushLocked();
    if (!read(session->vid, bookId, *record) || !uploadable(*record, WeReadReadingTimePolicy::transportAvailable()))
      return true;
  }
  if (!placeable(*record)) return true;
  const bool ok = bobo::net::online() && syncOne(*record, cancelled);
  refreshPending();
  return ok;
}
namespace {
// Opening the app and signing in (also at boot) count in the background: the scan reads
// one record per book on the card (~0.9 s for twenty), which the main loop must not wait
// for. Until it ends the last counts stand; the status follows it.
std::atomic<bool> scanRunning{false}, scanAgain{false};
void scanTask(void*) {
  bobo::os::sleep_ms(1500);  // the screen that asked draws first (a shelf's covers, a book)
  for (;;) {
    scanAgain.store(false);
    refreshPending();
    const Status now = state.load();
    if (now == Status::Idle || now == Status::Pending)
      state.store(booksPending.load() ? Status::Pending : Status::Idle);
    if (scanAgain.load()) continue;
    scanRunning.store(false);
    // A request between the check and the store: take it up again.
    if (!scanAgain.load() || scanRunning.exchange(true)) break;
  }
  bobo::os::task_exit();
}
void refreshPendingSoon() {
  if (!weread::installed()) return;
  if (scanRunning.exchange(true)) {
    scanAgain.store(true);
    return;
  }
  if (!bobo::os::spawn({"wr_records", 6144, 1, bobo::os::Core::Background}, scanTask, nullptr)) {
    scanRunning.store(false);
    refreshPending();  // no room for a task: count here
  }
}
}  // namespace
bool discardForUninstall() {
  if (scanRunning.load()) return false;
  std::lock_guard<std::mutex> lock(mutex);
  // A later flush must never recreate a ledger we just removed, nor send it on a reinstall.
  current = {}; slots[0] = {}; slots[1] = {}; legacy = {};
  open = ready = dirty = moved = rebaseline = false;
  offer = {}; readingBook = false;
  urgent = false; closing = false; closingRun = false; checkOpen = false; checkTried = false;
  sleepUpload = false; sleepStarted = false; sleepBook[0] = 0;
  secondsPending = 0; positionsPending = 0; booksPending = 0; lastAttempt = 0;
  state = Status::Idle;
  return true;
}
void appOpened() {
  if (!weread::installed()) return;
  // A rejected login stays rejected until the account signs in again
  // (accountUpdated); reopening the app must not retry it.
  if (state.load() != Status::LoginRequired) {
    state.store(booksPending.load() ? Status::Pending : Status::Idle);
    urgent.store(true);
  }
  refreshPendingSoon();
}
void accountUpdated() {
  if (!weread::installed()) return;
  state.store(booksPending.load() ? Status::Pending : Status::Idle);
  urgent.store(true);
  lastAttempt = 0;
  refreshPendingSoon();
}

void requestCloudCheck() {
  if (!weread::installed()) return;
  checkTried.store(false);
  checkOpen.store(true);
}
bool movedSinceOpen() {
  std::lock_guard<std::mutex> lock(mutex);
  return open && moved;
}
bool openRecord(Ledger& out) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!open) return false;
  backfillChangeTimeLocked(current);
  out = current;
  return true;
}
bool takeOffer(CloudMark& mark, reading::SyncVerdict& verdict) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!open || !offer.ready) return false;
  offer.ready = false;
  mark = offer.mark;
  verdict = offer.verdict;
  return true;
}
void adoptCloud(const CloudMark& mark) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!open) return;
  const Counted before(current);
  acknowledgePosition(current, current.positionSequence);
  current.seen = mark;
  current.held = {};
  offer = {};
  // The page the jump lands on is the new baseline, not a move.
  rebaseline = ready;
  dirty = true;
  flushLocked();
  recount(before, current);
}
void keepLocal(const CloudMark& mark) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!open) return;
  const Counted before(current);
  current.seen = mark;
  current.held = {};
  offer = {};
  ++current.positionSequence;
  current.localChangedAt = WeReadStore::serverNow();
  changeMillis = bobo::time::millis();
  moved = true;
  urgent.store(true);
  dirty = true;
  flushLocked();
  recount(before, current);
}

Status status() { return state.load(); }
const char* statusName(const Status value) {
  switch (value) {
    case Status::Idle:
      return "idle";
    case Status::Pending:
      return "pending";
    case Status::Syncing:
      return "interrupted";
    case Status::Synced:
      return "synced";
    case Status::NetworkError:
      return "network error";
    case Status::LoginRequired:
      return "WeRead login required";
    case Status::VerificationPending:
      return "upload not verified yet";
    case Status::Unsupported:
      return "position cannot be placed";
    case Status::StorageError:
      return "SD card error";
    case Status::TimePending:
      return "reading time pending";
  }
  return "?";
}
bool activeBook() { return readingBook.load(); }
uint32_t pendingSeconds() { return secondsPending.load(); }
uint32_t pendingBooks() { return booksPending.load(); }
uint32_t pendingPositions() { return positionsPending.load(); }
std::string pendingDescription() {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  auto detail = makeUniqueNoThrow<WeReadStore::BookDetailHeader>();
  if (!session || !record || !detail || !WeReadStore::loadSession(*session)) return tr(STR_RS_LOGIN);
  flush();
  std::string text;
  text.reserve(2048);
  auto dir = bobo::storage::open(directory(session->vid).c_str());
  for (auto file = dir.openNextFile(); file && text.size() < 4096; file = dir.openNextFile()) {
    char name[72];
    file.getName(name, sizeof(name));
    const size_t n = strlen(name);
    if (n < 3 || (strcmp(name + n - 2, ".0") && strcmp(name + n - 2, ".1"))) continue;
    const bool second = name[n - 1] == '1';
    name[n - 2] = 0;
    if (second && bobo::storage::exists(path(session->vid, name, 0).c_str())) continue;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!read(session->vid, name, *record) || !countsPosition(*record)) continue;
    }
    bobo::storage::File meta;
    const auto bookDir = WeReadStore::bookDirectory(name);
    const bool hasTitle = WeReadStore::openBookDetail(bookDir, *detail, meta) && detail->title[0];
    text += hasTitle ? detail->title : name;
    text += '\n';
    WeReadNativeRead::Position position;
    text += positionFor(*record, position) ? tr(STR_CFG_QUEUE_READY) : tr(STR_CFG_QUEUE_SOURCE);
    text += "\n\n";
  }
  if (text.empty()) text = tr(STR_CFG_QUEUE_EMPTY);
  return text;
}
void refreshPending() {
  if (!weread::installed()) return;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record) return;
  if (!WeReadStore::loadSession(*session) || !WeReadCommunity::validBookId(session->vid)) {
    secondsPending = 0;
    booksPending = 0;
    positionsPending = 0;
    return;
  }
  // The lock spans the scan and the stores (twenty books: ~0.9 s): a page turn's recount()
  // in between would be overwritten by totals read from the card, and its upload skipped.
  std::lock_guard<std::mutex> lock(mutex);
  flushLocked();
  uint32_t seconds = 0, books = 0, positions = 0;
  auto dir = bobo::storage::open(directory(session->vid).c_str());
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    char name[72];
    file.getName(name, sizeof(name));
    const size_t n = strlen(name);
    if (n < 3 || (strcmp(name + n - 2, ".0") && strcmp(name + n - 2, ".1"))) continue;
    const bool second = name[n - 1] == '1';
    name[n - 2] = 0;
    if (second && bobo::storage::exists(path(session->vid, name, 0).c_str())) continue;
    if (read(session->vid, name, *record) && countsBook(*record)) {
      seconds += record->seconds - record->acknowledgedSeconds;
      ++books;
      if (countsPosition(*record)) ++positions;
    }
  }
  secondsPending.store(seconds);
  booksPending.store(books);
  positionsPending.store(positions);
}
void inspectPending() {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session)) return;
  flush();
  auto dir = bobo::storage::open(directory(session->vid).c_str());
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    char name[72];
    file.getName(name, sizeof(name));
    const size_t n = strlen(name);
    if (n < 3 || strcmp(name + n - 2, ".0")) continue;
    name[n - 2] = 0;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!read(session->vid, name, *record) || !pendingPosition(*record)) continue;
    }
    WeReadNativeRead::Position position;
    const bool mapped = positionFor(*record, position);
    LOG_INF("RDSYNC", "Pending book=%s spine=%u offset=%u sourceMapped=%u shelf=%u held=%u", name,
            record->position.spine, record->position.visibleOffset, unsigned(mapped),
            unsigned(WeReadStore::isBookOnShelf(name)), unsigned(hasMark(record->held)));
  }
}
void inspectRecord(const char* id) {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session)) return;
  std::lock_guard<std::mutex> lock(mutex);
  flushLocked();
  if (!read(session->vid, id, *record)) {
    LOG_INF("RDSYNC", "Record book=%s: none", id);
    return;
  }
  LOG_INF("RDSYNC",
          "Record book=%s seconds=%u ackSeconds=%u position=%u ackPosition=%u spine=%u offset=%u percent=%u flight=%u "
          "flightSeconds=%u lastRead=%u localChanged=%u",
          id, record->seconds, record->acknowledgedSeconds, record->positionSequence, record->acknowledgedPosition,
          record->position.spine, record->position.visibleOffset, record->position.percent, record->inFlight,
          record->flightSeconds, record->lastReadAt, record->localChangedAt);
  LOG_INF("RDSYNC", "Record book=%s seen=%u/%u %u%% updated=%u held=%u/%u %u%% updated=%u open=%u moved=%u", id,
          record->seen.chapterUid, record->seen.chapterOffset, record->seen.percent, record->seen.updatedAt,
          record->held.chapterUid, record->held.chapterOffset, record->held.percent, record->held.updatedAt,
          unsigned(sameCurrent(*record)), unsigned(sameCurrent(*record) && moved));
}
bool prepareCompatibility(const char* bookId) {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session)) return false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!flushLocked() || !read(session->vid, bookId, *record)) return false;
  }
  WeReadNativeRead::Position position;
  if (!positionFor(*record, position)) return false;
  return WeReadCompatibilitySync::report(bookId, position, 0, session->vid).result == WeReadNativeRead::Result::Ok;
}
bool verifyCompatibility(const char* bookId, uint32_t seconds) {
  if (!WeReadReadingTimePolicy::allowsReport(seconds)) {
    state.store(Status::Unsupported);
    return false;
  }
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session)) return false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!flushLocked() || !read(session->vid, bookId, *record) ||
        record->seconds - record->acknowledgedSeconds < seconds)
      return false;
  }
  const bool ok = syncOne(*record, nullptr, std::min<uint32_t>(300, seconds));
  refreshPending();
  LOG_INF("RDSYNC", "Recorded-time verification result=%u remaining=%u", unsigned(ok), pendingSeconds());
  return ok;
}
bool synchronize(bool all, const std::atomic<bool>* cancelled) {
  if (!weread::installed()) return false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!flushLocked()) return false;
  }
  state.store(Status::Syncing);
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto record = makeUniqueNoThrow<Ledger>();
  if (!session || !record || !WeReadStore::loadSession(*session) || !WeReadCommunity::validBookId(session->vid)) {
    state.store(Status::LoginRequired);
    return false;
  }
  bool success = true;
  unsigned sent = 0;
  char handled[64] = {};
  if (checkOpen.exchange(false) && bobo::net::online()) {
    success = reconcileOpen(cancelled, handled, sizeof(handled));
    const auto failure = state.load();
    if (!success && (failure == Status::LoginRequired || failure == Status::NetworkError)) {
      refreshPending();
      return false;
    }
  }
  auto dir = bobo::storage::open(directory(session->vid).c_str());
  for (auto file = dir.openNextFile(); file && (all || sent < 3); file = dir.openNextFile()) {
    char name[72];
    file.getName(name, sizeof(name));
    const size_t n = strlen(name);
    if (n < 3 || (strcmp(name + n - 2, ".0") && strcmp(name + n - 2, ".1"))) continue;
    const bool second = name[n - 1] == '1';
    name[n - 2] = 0;
    if (second && bobo::storage::exists(path(session->vid, name, 0).c_str())) continue;
    if (handled[0] && !strcmp(name, handled)) continue;
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!read(session->vid, name, *record) || !uploadable(*record, WeReadReadingTimePolicy::transportAvailable()))
        continue;
    }
    if (!placeable(*record)) continue;
    if (!bobo::net::online()) {
      state.store(Status::NetworkError);
      success = false;
      break;
    }
    do {
      if (cancelled && cancelled->load()) {
        success = false;
        break;
      }
      if (!syncOne(*record, cancelled)) {
        success = false;
        break;
      }
      ++sent;
      if (!all || sent >= 64) break;
      {
        std::lock_guard<std::mutex> lock(mutex);
        if (!read(session->vid, name, *record)) {
          success = false;
          break;
        }
      }
    } while (uploadable(*record, WeReadReadingTimePolicy::transportAvailable()));
    // A rejected login or a lost network fails every other book the same way.
    const auto failure = state.load();
    if (!success && (failure == Status::LoginRequired || failure == Status::NetworkError)) break;
    if ((cancelled && cancelled->load()) || sent >= 64) break;
  }
  refreshPending();
  if (success)
    state.store(!WeReadReadingTimePolicy::transportAvailable() && secondsPending.load() ? Status::TimePending
                : booksPending.load()                                                   ? Status::Pending
                                                                                        : Status::Synced);
  return success;
}
}  // namespace WeReadReadingSync
