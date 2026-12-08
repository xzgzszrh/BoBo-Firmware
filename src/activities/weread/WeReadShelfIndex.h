#pragma once

#include <bobo/storage.h>
#include <WeReadStore.h>

#include <cstdint>
#include <vector>

// An in-RAM view over /.bobo/weread/shelf.bin.
//
// The shelf file is the single source of truth for every account-scoped screen
// (Recent, Shelf, Me), and on a large account it holds a thousand 944-byte
// records -- far too much to hold resident. This keeps only 16-bit record
// positions per bucket (2 KB for a 1000-book shelf) and reads the record it
// needs on demand through the already-open file handle.
//
// Buckets exist because WeRead mixes product lines on one shelf and each tab
// wants a different slice: the Shelf tab segregates ebooks from official
// accounts (they need different readers), and the Recent tab wants only what
// the account has actually opened, newest first.
class WeReadShelfIndex {
 public:
  enum class Bucket : uint8_t {
    Books,             // BookKind::Ebook only -- what the reader can open today
    OfficialAccounts,  // BookKind::OfficialAccount
    Other,             // comics and audio: visible, but not openable yet
    Recent,            // readUpdateTime > 0, newest first, capped at kRecentLimit
  };

  // The Recent tab shows a continue-reading card plus a short list; more than
  // this is what the Shelf tab is for.
  static constexpr uint32_t kRecentLimit = 20;

  // (Re)opens shelf.bin and rebuilds every bucket. Returns false when the file
  // is missing or unreadable, which is also the not-yet-logged-in state.
  bool refresh();
  void close();

  bool valid() const { return opened_; }
  // Total records in the file, including kinds no bucket shows.
  uint32_t total() const { return total_; }
  uint32_t size(Bucket bucket) const;
  // Reads the record at `position` within `bucket`. False on a bad position or
  // an I/O error.
  bool read(Bucket bucket, uint32_t position, WeReadStore::ShelfRecord& out) const;
  // Underlying shelf.bin record position, for callers that need to address the
  // file directly (cover cache paths, download jobs).
  uint32_t recordIndex(Bucket bucket, uint32_t position) const;

  uint32_t finishedCount() const { return finishedCount_; }

 private:
  const std::vector<uint16_t>* bucketFor(Bucket bucket) const;

  mutable bobo::storage::File file_;
  std::vector<uint16_t> books_;
  std::vector<uint16_t> officialAccounts_;
  std::vector<uint16_t> other_;
  std::vector<uint16_t> recent_;
  uint32_t total_ = 0;
  // Seconds spent across every book on the shelf (logged on refresh).
  uint32_t totalReadingTimeSec_ = 0;
  uint32_t finishedCount_ = 0;
  bool opened_ = false;
};
