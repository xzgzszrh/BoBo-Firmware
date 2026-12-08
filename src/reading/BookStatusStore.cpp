#include "BookStatusStore.h"
#include "reading/WeReadBookPath.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "LibraryEvents.h"
#include "library/LibraryBuilder.h"
#include "library/LibraryIndexFile.h"
#include "library/LibraryText.h"
#include "util/BookProgress.h"
#include <bobo/time.h>
namespace reading {
namespace {
constexpr char kPath[] = BOBO_SD_LIBRARY_DIR "/status.bin";
constexpr char kTmpPath[] = BOBO_SD_LIBRARY_DIR "/status.tmp";
constexpr char kMagic[4] = {'B', 'R', 'S', '1'};
constexpr uint8_t kVersion = 1;
constexpr size_t kHeaderBytes = 16;
constexpr size_t kEntryBytes = 20;
// Entries per read or write: 1280 bytes of heap, released after the file pass.
constexpr size_t kChunk = 64;
// Bounds a damaged count before anything is allocated (the index caps at 4096 books).
constexpr uint32_t kMaxEntries = 8192;
// Index records per locked read in the sweep: 4 KB, one aligned tile.
constexpr uint16_t kSweepChunk = 32;

void putU16(uint8_t* p, const uint16_t v) { memcpy(p, &v, sizeof(v)); }
void putU32(uint8_t* p, const uint32_t v) { memcpy(p, &v, sizeof(v)); }
void putU64(uint8_t* p, const uint64_t v) { memcpy(p, &v, sizeof(v)); }
template <typename T>
T get(const uint8_t* p) {
  T v;
  memcpy(&v, p, sizeof(v));
  return v;
}

bool hashLess(const BookStatusStore::Entry& e, const uint64_t hash) { return e.pathHash < hash; }
}  // namespace

uint32_t utcNow() {
  const time_t now = time(nullptr);
  // Before 2025: the clock was never set.
  return now >= 1735689600 ? static_cast<uint32_t>(now) : 0;
}

BookStatusStore& BookStatusStore::instance() {
  static BookStatusStore store;
  return store;
}

uint64_t BookStatusStore::hashOf(const std::string& path) { return library::clixPathHash(path.data(), path.size()); }

ReadState BookStatusStore::stateOf(const Entry& entry) {
  if (entry.flags & kMarkedFinished) return ReadState::Finished;
  if (entry.flags & kMarkedUnread) return ReadState::Unread;
  if (entry.permille >= kFinishedPermille) return ReadState::Finished;
  return entry.permille > 0 ? ReadState::Reading : ReadState::Unread;
}

void BookStatusStore::loadLocked() {
  if (loaded_) return;
  loaded_ = true;
  entries_.clear();
  bobo::storage::File file;
  if (!bobo::storage::exists(kPath) || !bobo::storage::openFileForRead("BRSTAT", kPath, file)) return;
  uint8_t head[kHeaderBytes] = {};
  if (file.read(head, sizeof(head)) != static_cast<int>(sizeof(head)) || memcmp(head, kMagic, 4) != 0 ||
      head[4] != kVersion) {
    LOG_ERR("BRSTAT", "Unreadable status file; starting empty");
    return;
  }
  const uint32_t count = get<uint32_t>(head + 8);  // head[12..15] reserved
  if (count > kMaxEntries) {
    LOG_ERR("BRSTAT", "Status file count %u out of range", static_cast<unsigned>(count));
    return;
  }
  auto buf = makeUniqueNoThrow<uint8_t[]>(kChunk * kEntryBytes);
  if (!buf) {
    LOG_ERR("BRSTAT", "OOM: status read buffer");
    return;
  }
  entries_.reserve(count);
  for (uint32_t done = 0; done < count;) {
    const size_t n = std::min<size_t>(kChunk, count - done);
    if (file.read(buf.get(), n * kEntryBytes) != static_cast<int>(n * kEntryBytes)) break;
    for (size_t i = 0; i < n; ++i) {
      const uint8_t* p = buf.get() + i * kEntryBytes;
      Entry e;
      e.pathHash = get<uint64_t>(p);
      e.fileSize = get<uint32_t>(p + 8);
      e.lastOpened = get<uint32_t>(p + 12);
      e.permille = std::min<uint16_t>(1000, get<uint16_t>(p + 16));
      e.flags = p[18];
      entries_.push_back(e);
    }
    done += n;
  }
  // Written sorted; re-sorted in case the file was not.
  std::sort(entries_.begin(), entries_.end(),
            [](const Entry& a, const Entry& b) { return a.pathHash < b.pathHash; });
  entries_.erase(std::unique(entries_.begin(), entries_.end(),
                             [](const Entry& a, const Entry& b) { return a.pathHash == b.pathHash; }),
                 entries_.end());
  LOG_INF("BRSTAT", "Loaded %u book states", static_cast<unsigned>(entries_.size()));
}

BookStatusStore::Entry* BookStatusStore::findLocked(const uint64_t hash) {
  loadLocked();
  auto it = std::lower_bound(entries_.begin(), entries_.end(), hash, hashLess);
  return it != entries_.end() && it->pathHash == hash ? &*it : nullptr;
}

BookStatusStore::Entry& BookStatusStore::upsertLocked(const uint64_t hash, const uint32_t fileSize) {
  loadLocked();
  auto it = std::lower_bound(entries_.begin(), entries_.end(), hash, hashLess);
  if (it == entries_.end() || it->pathHash != hash) {
    Entry e;
    e.pathHash = hash;
    e.fileSize = fileSize;
    it = entries_.insert(it, e);
    changedLocked();
  } else if (fileSize && it->fileSize != fileSize) {
    it->fileSize = fileSize;
    changedLocked();
  }
  return *it;
}

void BookStatusStore::changedLocked() {
  dirty_ = true;
  revision_.fetch_add(1);
}

bool BookStatusStore::find(const uint64_t hash, Entry& out) {
  std::lock_guard<std::mutex> lock(mutex_);
  const Entry* e = findLocked(hash);
  if (!e) return false;
  out = *e;
  return true;
}

bool BookStatusStore::contains(const uint64_t hash) {
  std::lock_guard<std::mutex> lock(mutex_);
  return findLocked(hash) != nullptr;
}

ReadState BookStatusStore::state(const uint64_t hash) {
  std::lock_guard<std::mutex> lock(mutex_);
  const Entry* e = findLocked(hash);
  return e ? stateOf(*e) : ReadState::Unread;
}

void BookStatusStore::setProgress(const uint64_t hash, const uint32_t fileSize, const uint16_t permille) {
  std::lock_guard<std::mutex> lock(mutex_);
  Entry& e = upsertLocked(hash, fileSize);
  const uint16_t clamped = std::min<uint16_t>(1000, permille);
  if (e.permille == clamped) return;
  // A marked-unread book that is being read again is just being read.
  if (e.permille != 0 || clamped != 0) e.flags &= static_cast<uint8_t>(~kMarkedUnread);
  e.permille = clamped;
  changedLocked();
}

void BookStatusStore::setMark(const uint64_t hash, const uint32_t fileSize, const ReadState mark) {
  std::lock_guard<std::mutex> lock(mutex_);
  Entry& e = upsertLocked(hash, fileSize);
  uint8_t flags = e.flags & static_cast<uint8_t>(~(kMarkedFinished | kMarkedUnread));
  if (mark == ReadState::Finished) flags |= kMarkedFinished;
  if (mark == ReadState::Unread) flags |= kMarkedUnread;
  if (flags == e.flags) return;
  e.flags = flags;
  changedLocked();
}

void BookStatusStore::touchOpened(const uint64_t hash, const uint32_t fileSize) {
  std::lock_guard<std::mutex> lock(mutex_);
  Entry& e = upsertLocked(hash, fileSize);
  const uint32_t now = utcNow();
  // Without a clock the book still moves up: one past the newest known open.
  uint32_t stamp = now;
  if (!stamp) {
    for (const auto& other : entries_) stamp = std::max(stamp, other.lastOpened);
    stamp = stamp ? stamp + 1 : 1;
  }
  e.lastOpened = stamp;
  changedLocked();
}

void BookStatusStore::restart(const uint64_t hash) {
  std::lock_guard<std::mutex> lock(mutex_);
  Entry* e = findLocked(hash);
  if (!e || (e->permille == 0 && !(e->flags & (kMarkedFinished | kMarkedUnread)))) return;
  e->permille = 0;
  e->flags &= static_cast<uint8_t>(~(kMarkedFinished | kMarkedUnread));
  changedLocked();
}

void BookStatusStore::rekey(const uint64_t from, const uint64_t to) {
  if (from == to) return;
  std::lock_guard<std::mutex> lock(mutex_);
  Entry* e = findLocked(from);
  if (!e) return;
  Entry moved = *e;
  moved.pathHash = to;
  entries_.erase(entries_.begin() + (e - entries_.data()));
  auto it = std::lower_bound(entries_.begin(), entries_.end(), to, hashLess);
  if (it != entries_.end() && it->pathHash == to)
    *it = moved;
  else
    entries_.insert(it, moved);
  changedLocked();
}

void BookStatusStore::erase(const uint64_t hash) {
  std::lock_guard<std::mutex> lock(mutex_);
  Entry* e = findLocked(hash);
  if (!e) return;
  entries_.erase(entries_.begin() + (e - entries_.data()));
  changedLocked();
}

void BookStatusStore::retainOnly(const uint64_t* sortedHashes, const size_t count) {
  std::lock_guard<std::mutex> lock(mutex_);
  loadLocked();
  const size_t before = entries_.size();
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                [&](const Entry& e) {
                                  return !std::binary_search(sortedHashes, sortedHashes + count, e.pathHash);
                                }),
                 entries_.end());
  if (entries_.size() != before) changedLocked();
}

void BookStatusStore::recentlyOpened(std::vector<std::pair<uint64_t, uint32_t>>& out) {
  out.clear();
  std::lock_guard<std::mutex> lock(mutex_);
  loadLocked();
  for (const auto& e : entries_)
    if (e.lastOpened) out.emplace_back(e.pathHash, e.lastOpened);
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
}

bool BookStatusStore::saveLocked() {
  if (!dirty_) return true;
  bobo::storage::ensureDirectoryExists(sdpaths::kLibraryDir);
  auto buf = makeUniqueNoThrow<uint8_t[]>(kChunk * kEntryBytes);
  if (!buf) {
    LOG_ERR("BRSTAT", "OOM: status write buffer");
    return false;
  }
  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForWrite("BRSTAT", kTmpPath, file)) return false;
    uint8_t head[kHeaderBytes] = {};
    memcpy(head, kMagic, 4);
    head[4] = kVersion;
    putU32(head + 8, static_cast<uint32_t>(entries_.size()));
    bool ok = file.write(head, sizeof(head)) == sizeof(head);
    for (size_t done = 0; ok && done < entries_.size();) {
      const size_t n = std::min(kChunk, entries_.size() - done);
      memset(buf.get(), 0, n * kEntryBytes);
      for (size_t i = 0; i < n; ++i) {
        const Entry& e = entries_[done + i];
        uint8_t* p = buf.get() + i * kEntryBytes;
        putU64(p, e.pathHash);
        putU32(p + 8, e.fileSize);
        putU32(p + 12, e.lastOpened);
        putU16(p + 16, e.permille);
        p[18] = e.flags;
      }
      ok = file.write(buf.get(), n * kEntryBytes) == n * kEntryBytes;
      done += n;
    }
    if (!ok || !file.close()) {
      LOG_ERR("BRSTAT", "Status write failed");
      bobo::storage::remove(kTmpPath);
      return false;
    }
  }
  if (!bobo::storage::replaceFile(kTmpPath, kPath)) {
    LOG_ERR("BRSTAT", "Status install failed");
    return false;
  }
  dirty_ = false;
  return true;
}

void BookStatusStore::save() {
  std::lock_guard<std::mutex> lock(mutex_);
  saveLocked();
}

void BookStatusStore::sweepIndex() {
  // A first sweep of a large card lists every book: PSRAM, not internal RAM.
  struct Pending {
    uint64_t hash;
    uint32_t size;
    psram::String path;
  };
  std::vector<uint64_t, psram::Allocator<uint64_t>> all;
  std::vector<Pending, psram::Allocator<Pending>> pending;
  std::vector<std::string> folders;
  auto chunk = makeUniqueNoThrow<library::ClixRecord[]>(kSweepChunk);
  if (!chunk) {
    LOG_ERR("BRSTAT", "OOM: sweep chunk");
    return;
  }
  uint16_t total = 0;
  uint32_t indexSize = 0;
  {
    std::lock_guard<std::mutex> lock(library::libraryFileMutex());
    library::LibraryIndexFile index;
    if (!bobo::storage::exists(library::libraryIndexPath()) || !index.open(library::libraryIndexPath())) return;
    total = index.bookCount();
    indexSize = index.header().selfSize;
    if (!index.readFolderPaths(folders)) return;
  }
  all.reserve(total);
  // A chunk per lock, so the shelf can page while the sweep runs.
  for (uint16_t first = 0; first < total; first += kSweepChunk) {
    std::lock_guard<std::mutex> lock(library::libraryFileMutex());
    library::LibraryIndexFile index;
    if (!index.open(library::libraryIndexPath()) || index.header().selfSize != indexSize ||
        index.bookCount() != total)
      return;  // replaced meanwhile: the next scan sweeps the new one
    const uint16_t n = std::min<uint16_t>(kSweepChunk, total - first);
    if (!index.readRecords(first, n, chunk.get())) return;
    for (uint16_t i = 0; i < n; ++i) {
      uint64_t hash = 0;
      if (!index.readPathHash(chunk[i], hash)) continue;
      all.push_back(hash);
      if (contains(hash)) continue;
      std::string name;
      if (chunk[i].folderId >= folders.size() || !index.readName(chunk[i], name)) continue;
      const std::string path = library::joinLibraryPath(folders[chunk[i].folderId], name);
      pending.push_back({hash, chunk[i].fileSize, psram::String(path.data(), path.size())});
    }
    bobo::time::delay(1);
  }
  std::sort(all.begin(), all.end());
  retainOnly(all.data(), all.size());
  for (const auto& book : pending) {
    const std::string path(book.path.data(), book.path.size());
    if (!bookPathAvailable(path)) continue;
    uint16_t permille = 0;
    // A book with no saved position was never opened: no metadata load.
    if (bobo::storage::exists((bookCachePath(path) + "/progress.bin").c_str())) {
      const int percent = loadBookProgress(path);
      if (percent > 0) permille = static_cast<uint16_t>(percent * 10);
    }
    // Creates the entry even at 0: the book has been looked at.
    setProgress(book.hash, book.size, permille);
    bobo::time::delay(1);
  }
  save();
  LOG_INF("BRSTAT", "Sweep: %u books, %u new", static_cast<unsigned>(all.size()),
          static_cast<unsigned>(pending.size()));
}

}  // namespace reading
