#pragma once

#include <string>
#include <utility>
#include <vector>

#include "BookStatusStore.h"
#include "ShelfSource.h"
#include "library/LibraryIndexFile.h"
#include "util/PsramString.h"

namespace reading {

// BoBo阅读's 书库: the EPUB, TXT and Markdown books of the library index
// (library::LibraryIndexFile, built by LibraryScanner), filtered by read state
// (BookStatusStore) and sorted. Per book only its row order, path hash and
// state stay resident (PSRAM, ~27 bytes a book); titles, paths, covers and
// progress are read for the visible page.
class LocalShelfSource final : public ShelfSource {
 public:
  // Comic: CBZ files and image folders (the 漫画 filter), by name.
  enum class Filter : uint8_t { All, Reading, Unread, Finished, Comic };
  // CrossPointSettings::BOBOREAD_SORT order.
  enum class Sort : uint8_t { Recent, Title, Author, Added };

  // What the detail page shows of one book.
  struct BookInfo {
    std::string path;
    std::string title;
    std::string author;
    uint32_t fileSize = 0;
    uint32_t addedFat = 0;  // FAT date << 16 | time of the file, 0 = unknown
    uint32_t lastOpened = 0;
    uint16_t permille = 0;
    ReadState state = ReadState::Unread;
    bool indexed = false;
    bool plainText = false;
    bool engineFile = false;
  };

  size_t count() const override { return rows_.size(); }
  const ShelfItem* item(size_t index) const override;
  // Re-reads the index header and the read states; true when the rows changed.
  bool refresh() override;
  bool prepare(size_t first, size_t last) override;
  // Opens the book in the reader (reading::openLocalBook); nullptr.
  std::unique_ptr<Activity> open(size_t index, GfxRenderer& renderer, MappedInputManager& input) override;
  // Deletes the book file with its reading cache, cover, read state and recent entry.
  bool remove(size_t index) override;
  uint32_t capabilities() const override { return kShelfCanRefresh | kShelfCanRemove | kShelfCanDetails; }
  bool tag(const ShelfItem& item, ShelfTag& out) const override;
  bool progressLabel(const ShelfItem& item, char* out, size_t size) const override;
  void drawPlaceholder(const GfxRenderer& renderer, const ShelfItem& item, const Rect& bounds) const override;

  Filter filter() const { return filter_; }
  Sort sort() const { return sort_; }
  void setFilter(Filter filter);
  void setSort(Sort sort);
  // 搜索: only books whose title, author or file name contains `query`
  // (ASCII case folded); empty = all.
  void setQuery(const std::string& query);
  const std::string& query() const { return query_; }
  bool isComic(size_t index) const;
  bool hasIndex() const { return indexed_; }
  // Books in the whole library, and how many are being read / finished.
  uint16_t bookCount() const { return static_cast<uint16_t>(byHash_.size()); }
  bool formatsChanged() const { return indexed_ && extraFormats_ != indexedFormats_; }
  unsigned readingCount() const { return readingCount_; }
  unsigned finishedCount() const { return finishedCount_; }
  ReadState stateAt(size_t index) const;
  // A book deleted since the index was built: hidden until the next build drops it.
  void forget(const std::string& path);
  // The book is in the index (浏览's 已在书库).
  bool contains(uint64_t pathHash) const;
  // 新: items of books the index first saw at or after `firstSeen` and that were
  // never opened carry kShelfNew. 0xFFFF (the default) marks none.
  void setNewSince(uint16_t firstSeen) { newSince_ = firstSeen; }
  uint16_t newSince() const { return newSince_; }
  // The firstSeen the index gives the next book that arrives.
  uint16_t nextFirstSeen() const { return nextFirstSeen_; }
  // 继续阅读: the most recently read book that is not finished.
  const ShelfItem* hero() const { return hasHero_ ? &hero_ : nullptr; }
  // 最近读过: the next books of the reader's recent list (finished ones too),
  // most recent first, at most kRecentMax.
  static constexpr size_t kRecentMax = 6;
  const std::vector<ShelfItem>& recent() const { return recent_; }
  // Read state of an item this source materialized.
  ReadState itemState(const ShelfItem& item) const;
  // 今年读过的图书: indexed books read to the end and last opened at or after
  // `sinceUtc` (BookStatusStore keeps no finish date: the last open stands in),
  // most recent first; the first `max` are read into `out`. Returns how many
  // there are; 0 for sinceUtc 0 (no trusted clock).
  unsigned finishedSince(uint32_t sinceUtc, std::vector<ShelfItem>& out, size_t max);
  // Picks up thumbnails made since the hero and recent books were read.
  void recheckCovers();
  // Visible EPUBs without a thumbnail: (book path, thumbnail path).
  void missingCovers(std::vector<std::pair<std::string, std::string>>& out) const;
  // The thumbnail a book's cover is generated into.
  static std::string coverPathFor(const std::string& bookPath);
  // Index, read state and file facts of a book (indexed or not).
  static bool describe(const std::string& path, BookInfo& out);

 private:
  template <typename T>
  using PsramVector = std::vector<T, psram::Allocator<T>>;
  struct HashOrdinal {
    uint64_t hash;
    uint16_t ordinal;
  };

  bool ensureIdentity(library::LibraryIndexFile& index);
  void refreshStates();
  bool rebuildRows(library::LibraryIndexFile& index);
  void rebuildHero(library::LibraryIndexFile& index);
  bool materialize(library::LibraryIndexFile& index, uint16_t ordinal, ShelfItem& out);
  uint16_t ordinalOf(uint64_t hash) const;

  PsramVector<uint16_t> rows_;     // record ordinals in display order
  PsramVector<uint64_t> hashes_;   // path hash per ordinal
  PsramVector<HashOrdinal> byHash_;
  PsramVector<uint8_t> states_;    // ReadState per ordinal
  enum RowKind : uint8_t { Hidden, Native, Comic, EngineFile };
  PsramVector<uint8_t> kinds_;  // Hides stale rows before the next index is installed.
  std::string query_;
  std::vector<uint16_t> forgotten_;  // ordinals deleted since the index was built (a handful)
  std::vector<ShelfItem> window_;
  size_t windowFirst_ = 0;
  ShelfItem hero_;
  bool hasHero_ = false;
  std::vector<ShelfItem> recent_;
  Filter filter_ = Filter::All;
  Sort sort_ = Sort::Recent;
  bool indexed_ = false;
  bool identityReady_ = false, wereadInstalled_ = false;
  uint32_t statesRevision_ = 0, recentRevision_ = 0;
  unsigned readingCount_ = 0, finishedCount_ = 0;
  // Header fields that change with every rebuild that changes anything.
  uint16_t bookCount_ = 0, nextFirstSeen_ = 0;
  uint16_t newSince_ = 0xFFFF;
  uint32_t indexSize_ = 0;
  uint16_t extraFormats_ = 0, indexedFormats_ = 0;
};

}  // namespace reading
