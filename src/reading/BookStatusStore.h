#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "util/PsramString.h"

namespace reading {

enum class ReadState : uint8_t { Unread, Reading, Finished };

// What BoBo阅读 knows about each local book beyond the library index: the
// progress it last saw, an explicit 读完 / 未读 mark and when the book was last
// opened here. Keyed by the index's path hash (library::clixPathHash), so the
// state survives index rebuilds; a move through the web page or WebDAV re-keys
// it (LibraryEvents). The library scan task fills in books the store has not
// seen (sweepIndex), so the 在读 / 未读 / 读完 filters work without opening
// every book. Entries sit in PSRAM, sorted by hash (24 bytes a book); the file
// is /.bobo/library/status.bin. Every method takes the store's mutex.
class BookStatusStore {
 public:
  enum Flag : uint8_t {
    kMarkedFinished = 1 << 0,
    // Overrides the saved progress until the reading position moves again.
    kMarkedUnread = 1 << 1,
  };
  struct Entry {
    uint64_t pathHash = 0;
    uint32_t fileSize = 0;
    uint32_t lastOpened = 0;  // UTC seconds; 0 = not opened from BoBo阅读 (or no clock)
    uint16_t permille = 0;    // local progress when last looked at
    uint8_t flags = 0;
    uint8_t reserved = 0;
  };
  // At or past this a book counts as read (the last page of most books).
  static constexpr uint16_t kFinishedPermille = 980;

  static BookStatusStore& instance();
  static uint64_t hashOf(const std::string& path);
  static ReadState stateOf(const Entry& entry);

  bool find(uint64_t hash, Entry& out);
  bool contains(uint64_t hash);
  ReadState state(uint64_t hash);
  // Creates the entry when missing. A changed position clears kMarkedUnread.
  void setProgress(uint64_t hash, uint32_t fileSize, uint16_t permille);
  // Finished / Unread set the mark, Reading clears both marks.
  void setMark(uint64_t hash, uint32_t fileSize, ReadState mark);
  void touchOpened(uint64_t hash, uint32_t fileSize);
  // 从头开始: progress and both marks cleared.
  void restart(uint64_t hash);
  void rekey(uint64_t from, uint64_t to);
  void erase(uint64_t hash);
  // Drops entries whose hash is not in `sortedHashes` (ascending).
  void retainOnly(const uint64_t* sortedHashes, size_t count);
  // Books opened here, most recent first: (hash, lastOpened).
  void recentlyOpened(std::vector<std::pair<uint64_t, uint32_t>>& out);
  // Moves whenever an entry changes; the shelf rebuilds filtered rows on it.
  uint32_t revision() const { return revision_.load(); }

  // Writes the file when something changed since the last save.
  void save();
  // Library scan task, after a build: records the progress of indexed books
  // the store has not seen and forgets books that left the index.
  void sweepIndex();

 private:
  BookStatusStore() = default;
  void loadLocked();
  Entry* findLocked(uint64_t hash);
  Entry& upsertLocked(uint64_t hash, uint32_t fileSize);
  void changedLocked();
  bool saveLocked();

  std::mutex mutex_;
  std::vector<Entry, psram::Allocator<Entry>> entries_;
  bool loaded_ = false;
  bool dirty_ = false;
  std::atomic<uint32_t> revision_{1};
};

// UTC seconds when the clock has been set, else 0.
uint32_t utcNow();

}  // namespace reading
