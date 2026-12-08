#include "LocalShelfSource.h"
#include "apps/AppEngines.h"

#include "reading/WeReadBookPath.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>

#include "ComicBooks.h"
#include "LibraryEvents.h"
#include "RecentBooksStore.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "library/LibraryBuilder.h"
#include "library/LibraryText.h"
#include "activities/reader/ProgressFile.h"
#include "util/BookProgress.h"

namespace reading {
namespace {
constexpr const char* kCoverDir = sdpaths::kLibraryCoversDir;
// Records per read: 4 KB, one aligned tile.
constexpr uint16_t kRecordChunk = 32;
constexpr uint16_t kNone = 0xFFFF;

// The index is read with the builder's install lock held, open to close.
struct IndexReader {
  std::lock_guard<std::mutex> lock{library::libraryFileMutex()};
  library::LibraryIndexFile file;
  bool ok = bobo::storage::exists(library::libraryIndexPath()) && file.open(library::libraryIndexPath());
};

// Saved progress in per-mille; 0 for a book never opened (no progress.bin, so
// no metadata load).
uint16_t progressFor(const std::string& path) {
  ProgressFile::recover(bookCachePath(path));
  if (!bobo::storage::exists((bookCachePath(path) + "/progress.bin").c_str())) return 0;
  const int percent = loadBookProgress(path);
  return percent > 0 ? static_cast<uint16_t>(percent * 10) : 0;
}

uint16_t engineProgress(const std::string& path) {
  const auto* recent = RECENT_BOOKS.find(path);
  return recent && !recent->app.empty() && recent->progress > 0 ? static_cast<uint16_t>(recent->progress * 10) : 0;
}

bool plainTextName(const std::string& path) {
  return FsHelpers::hasTxtExtension(path) || FsHelpers::hasMarkdownExtension(path);
}

bool matches(const LocalShelfSource::Filter filter, const ReadState state) {
  switch (filter) {
    case LocalShelfSource::Filter::Reading:
      return state == ReadState::Reading;
    case LocalShelfSource::Filter::Unread:
      return state == ReadState::Unread;
    case LocalShelfSource::Filter::Finished:
      return state == ReadState::Finished;
    default:
      return true;
  }
}
}  // namespace

std::string LocalShelfSource::coverPathFor(const std::string& bookPath) {
  char name[32];
  snprintf(name, sizeof(name), "/%016llx.bmp",
           static_cast<unsigned long long>(library::clixPathHash(bookPath.data(), bookPath.size())));
  return std::string(kCoverDir) + name;
}

const ShelfItem* LocalShelfSource::item(const size_t index) const {
  return index >= windowFirst_ && index - windowFirst_ < window_.size() ? &window_[index - windowFirst_] : nullptr;
}

ReadState LocalShelfSource::stateAt(const size_t index) const {
  if (index >= rows_.size() || rows_[index] >= states_.size()) return ReadState::Unread;
  return static_cast<ReadState>(states_[rows_[index]]);
}

uint16_t LocalShelfSource::ordinalOf(const uint64_t hash) const {
  const auto it = std::lower_bound(byHash_.begin(), byHash_.end(), hash,
                                   [](const HashOrdinal& e, const uint64_t h) { return e.hash < h; });
  return it != byHash_.end() && it->hash == hash ? it->ordinal : kNone;
}

bool LocalShelfSource::contains(const uint64_t pathHash) const { return ordinalOf(pathHash) != kNone; }

// Path hash of every record, read once per index generation. The hash sits at
// the head of each record's name blob; the blobs are laid out in record order,
// so consecutive reads mostly hit the sector SdFat already holds.
bool LocalShelfSource::ensureIdentity(library::LibraryIndexFile& index) {
  if (identityReady_) return true;
  const uint16_t total = index.bookCount();
  const bool installed = weread::installed();
  // Read the folder table once, not the full path per row (a walk of the table).
  std::vector<std::string> folders;
  if (!installed && !index.readFolderPaths(folders)) return false;
  hashes_.assign(total, 0);
  kinds_.assign(total, Hidden);
  byHash_.clear();
  byHash_.reserve(total);
  auto chunk = makeUniqueNoThrow<library::ClixRecord[]>(kRecordChunk);
  if (!chunk) {
    LOG_ERR("LIBIDX", "OOM: record chunk");
    return false;
  }
  for (uint16_t first = 0; first < total; first += kRecordChunk) {
    const uint16_t n = std::min<uint16_t>(kRecordChunk, total - first);
    if (!index.readRecords(first, n, chunk.get())) return false;
    for (uint16_t i = 0; i < n; ++i) {
      std::string name;
      if (!installed && (chunk[i].folderId >= folders.size() || isPrivateWeReadPath(folders[chunk[i].folderId]) ||
                         (pathEqualsFold(folders[chunk[i].folderId], "/WeRead") && index.readName(chunk[i], name) &&
                          ownedLegacyWeReadBook(library::joinLibraryPath(folders[chunk[i].folderId], name)))))
        continue;  // 微信读书 is not installed: its private rows of an older index stay Hidden
      uint64_t hash = 0;
      if (!index.readPathHash(chunk[i], hash)) continue;
      if (name.empty() && !index.readName(chunk[i], name)) continue;
      if (chunk[i].metadataStatus == library::CLIX_METADATA_ENGINE_FILE) {
        if (!(extraFormats_ & apps::engines::formatBit(apps::engines::formatOf(name)))) continue;
        kinds_[first + i] = EngineFile;
      } else {
        kinds_[first + i] = comics::formatLabel(name) ? Comic : Native;
      }
      hashes_[first + i] = hash;
      byHash_.push_back({hash, static_cast<uint16_t>(first + i)});
    }
  }
  std::sort(byHash_.begin(), byHash_.end(), [](const HashOrdinal& a, const HashOrdinal& b) { return a.hash < b.hash; });
  identityReady_ = true;
  statesRevision_ = 0;
  return true;
}

void LocalShelfSource::refreshStates() {
  auto& store = BookStatusStore::instance();
  const uint32_t revision = store.revision();
  if (statesRevision_ == revision && states_.size() == hashes_.size()) return;
  statesRevision_ = revision;
  states_.assign(hashes_.size(), static_cast<uint8_t>(ReadState::Unread));
  readingCount_ = finishedCount_ = 0;
  for (size_t i = 0; i < hashes_.size(); ++i) {
    if (kinds_[i] == Hidden) continue;
    const ReadState state = store.state(hashes_[i]);
    states_[i] = static_cast<uint8_t>(state);
    if (state == ReadState::Reading) ++readingCount_;
    if (state == ReadState::Finished) ++finishedCount_;
  }
}

bool LocalShelfSource::rebuildRows(library::LibraryIndexFile& index) {
  rows_.clear();
  window_.clear();
  windowFirst_ = 0;
  if (!ensureIdentity(index)) return false;
  refreshStates();
  const uint16_t total = index.bookCount();
  PsramVector<uint16_t> order;
  order.resize(total);
  bool ordered = false;
  if (total && sort_ == Sort::Author) ordered = index.readOrder(library::SortOrder::AuthorAsc, 0, total, order.data());
  if (total && (sort_ == Sort::Added || sort_ == Sort::Recent))
    ordered = index.readOrder(library::SortOrder::RecentDesc, 0, total, order.data());
  if (!ordered)  // title order is the record order
    for (uint16_t i = 0; i < total; ++i) order[i] = i;

  if (sort_ == Sort::Recent && total) {
    // Books opened lately first: the reader's recent list (opens from anywhere),
    // then what BoBo阅读 opened before that, then the newest arrivals.
    PsramVector<uint16_t> pinned;
    pinned.reserve(32);
    const auto pin = [&](const uint16_t ordinal) {
      if (ordinal != kNone && std::find(pinned.begin(), pinned.end(), ordinal) == pinned.end()) pinned.push_back(ordinal);
    };
    for (const auto& recent : RECENT_BOOKS.getBooks()) {
      if (!bookPathAvailable(recent.path) || recent.path.rfind(BOBO_SD_DATA_DIR "/", 0) == 0) continue;
      pin(ordinalOf(BookStatusStore::hashOf(recent.path)));
    }
    std::vector<std::pair<uint64_t, uint32_t>> opened;
    BookStatusStore::instance().recentlyOpened(opened);
    for (const auto& [hash, at] : opened) pin(ordinalOf(hash));
    if (!pinned.empty()) {
      PsramVector<uint8_t> isPinned(total, 0);
      for (const uint16_t o : pinned) isPinned[o] = 1;
      PsramVector<uint16_t> merged;
      merged.reserve(total);
      merged.insert(merged.end(), pinned.begin(), pinned.end());
      for (const uint16_t o : order)
        if (!isPinned[o]) merged.push_back(o);
      order = std::move(merged);
    }
  }
  // 搜索: one pass over the records' title, author and name while a query is set.
  PsramVector<uint8_t> hits;
  if (!query_.empty() && total) {
    hits.assign(total, 0);
    const auto fold = [](std::string s) {
      for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
      return s;
    };
    const std::string needle = fold(query_);
    auto chunk = makeUniqueNoThrow<library::ClixRecord[]>(kRecordChunk);
    std::string text;
    for (uint16_t first = 0; chunk && first < total; first += kRecordChunk) {
      const uint16_t n = std::min<uint16_t>(kRecordChunk, total - first);
      if (!index.readRecords(first, n, chunk.get())) break;
      for (uint16_t i = 0; i < n; ++i) {
        if (kinds_[first + i] == Hidden) continue;
        const bool hit = (index.readTitle(chunk[i], text) && fold(text).find(needle) != std::string::npos) ||
                         (index.readAuthor(chunk[i], text) && fold(text).find(needle) != std::string::npos) ||
                         (index.readName(chunk[i], text) && fold(text).find(needle) != std::string::npos);
        hits[first + i] = hit ? 1 : 0;
      }
    }
  }
  const auto keep = [&](const uint16_t o) {
    if (o >= kinds_.size() || kinds_[o] == Hidden || (filter_ == Filter::Comic && kinds_[o] != Comic)) return false;
    return query_.empty() || (o < hits.size() && hits[o]);
  };
  rows_.reserve(total);
  for (const uint16_t o : order)
    if (o < states_.size() && matches(filter_, static_cast<ReadState>(states_[o])) && keep(o) &&
        std::find(forgotten_.begin(), forgotten_.end(), o) == forgotten_.end())
      rows_.push_back(o);
  rebuildHero(index);
  return true;
}

// The first book of the reader's recent list that is local, in the index and
// not finished; the next kRecentMax indexed ones (finished or not) after it.
void LocalShelfSource::rebuildHero(library::LibraryIndexFile& index) {
  hasHero_ = false;
  recent_.clear();
  for (const auto& recent : RECENT_BOOKS.getBooks()) {
    if (hasHero_ && recent_.size() >= kRecentMax) break;
    if (!bookPathAvailable(recent.path) || recent.path.rfind(BOBO_SD_DATA_DIR "/", 0) == 0) continue;
    const uint16_t ordinal = ordinalOf(BookStatusStore::hashOf(recent.path));
    if (ordinal == kNone || ordinal >= states_.size()) continue;
    if (std::find(forgotten_.begin(), forgotten_.end(), ordinal) != forgotten_.end()) continue;
    if (!hasHero_ && static_cast<ReadState>(states_[ordinal]) != ReadState::Finished) {
      hasHero_ = materialize(index, ordinal, hero_);
      if (hasHero_) continue;
    }
    if (recent_.size() >= kRecentMax) continue;
    ShelfItem item;
    if (materialize(index, ordinal, item)) recent_.push_back(std::move(item));
  }
}

unsigned LocalShelfSource::finishedSince(const uint32_t sinceUtc, std::vector<ShelfItem>& out, const size_t max) {
  out.clear();
  if (!sinceUtc || !indexed_) return 0;
  std::vector<std::pair<uint64_t, uint32_t>> opened;
  BookStatusStore::instance().recentlyOpened(opened);  // most recent first
  std::optional<IndexReader> reader;
  unsigned total = 0;
  for (const auto& [hash, at] : opened) {
    if (at < sinceUtc) break;
    const uint16_t ordinal = ordinalOf(hash);
    if (ordinal == kNone || ordinal >= states_.size() || kinds_[ordinal] == Hidden ||
        static_cast<ReadState>(states_[ordinal]) != ReadState::Finished ||
        std::find(forgotten_.begin(), forgotten_.end(), ordinal) != forgotten_.end())
      continue;
    ++total;
    if (out.size() >= max) continue;
    if (!reader) reader.emplace();
    ShelfItem item;
    if (reader->ok && materialize(reader->file, ordinal, item)) out.push_back(std::move(item));
  }
  return total;
}

ReadState LocalShelfSource::itemState(const ShelfItem& item) const {
  return item.sourceIndex < states_.size() ? static_cast<ReadState>(states_[item.sourceIndex]) : ReadState::Unread;
}

void LocalShelfSource::recheckCovers() {
  const auto recheck = [](ShelfItem& item) {
    if (!item.coverBmpPath.empty() || item.path.empty() || (item.flags & (kShelfPlainText | kShelfEngineFile))) return;
    const std::string cover = coverPathFor(item.path);
    if (bobo::storage::exists(cover.c_str())) item.coverBmpPath = cover;
  };
  if (hasHero_) recheck(hero_);
  for (auto& item : recent_) recheck(item);
}

bool LocalShelfSource::materialize(library::LibraryIndexFile& index, const uint16_t ordinal, ShelfItem& out) {
  out = ShelfItem{};
  library::ClixRecord record;
  std::string path, text;
  if (!index.readRecord(ordinal, record) || !index.readPath(record, path) || !bookPathAvailable(path)) return false;
  // The title the book gives itself, else its file name without the extension.
  if (index.readTitle(record, text)) {
    out.title.assign(text.data(), text.size());
  } else if (index.readName(record, text)) {
    const std::string name = FsHelpers::getFileNameWithoutExtension(text);
    out.title.assign(name.data(), name.size());
  }
  if (index.readAuthor(record, text)) out.author.assign(text.data(), text.size());
  out.flags = plainTextName(path) ? kShelfPlainText : 0;
  out.sourceIndex = ordinal;
  const bool engineFile = record.metadataStatus == library::CLIX_METADATA_ENGINE_FILE;
  if (engineFile) out.flags |= kShelfEngineFile;
  else {
    const std::string cover = coverPathFor(path);
    if (bobo::storage::exists(cover.c_str())) out.coverBmpPath = cover;
  }
  const uint16_t permille = engineFile ? engineProgress(path) : progressFor(path);
  out.progressPerMille = permille;
  const uint64_t hash = ordinal < hashes_.size() ? hashes_[ordinal] : BookStatusStore::hashOf(path);
  // What the reader saved since the last look; the filters follow on the next refresh.
  BookStatusStore::instance().setProgress(hash, record.fileSize, permille);
  BookStatusStore::Entry entry;
  const bool known = BookStatusStore::instance().find(hash, entry);
  if (known) out.lastReadAt = entry.lastOpened;
  // 新: arrived after the mark, never opened and still unread.
  if (newSince_ != 0xFFFF && record.firstSeen >= newSince_ && permille == 0 && (!known || entry.lastOpened == 0) &&
      (ordinal >= states_.size() || static_cast<ReadState>(states_[ordinal]) == ReadState::Unread))
    out.flags |= kShelfNew;
  out.id = path;
  out.path = std::move(path);
  return true;
}

bool LocalShelfSource::refresh() {
  const auto enabled = apps::engines::installedExtraFormats();
  IndexReader reader;
  if (!reader.ok) {
    const bool changed = indexed_ || !rows_.empty();
    indexed_ = identityReady_ = hasHero_ = false;
    bookCount_ = 0;
    recent_.clear();
    rows_.clear();
    window_.clear();
    hashes_.clear();
    byHash_.clear();
    states_.clear();
    readingCount_ = finishedCount_ = 0;
    return changed;
  }
  const auto& head = reader.file.header();
  const bool sameIndex =
      indexed_ && wereadInstalled_ == weread::installed() && enabled == extraFormats_ &&
      head.extraFormats == indexedFormats_ && head.bookCount == bookCount_ &&
      head.nextFirstSeen == nextFirstSeen_ && head.selfSize == indexSize_;
  const auto recentRevision = RECENT_BOOKS.revision();
  if (sameIndex && statesRevision_ == BookStatusStore::instance().revision() && recentRevision_ == recentRevision)
    return false;
  recentRevision_ = recentRevision;
  if (!sameIndex) {
    extraFormats_ = enabled;
    indexedFormats_ = head.extraFormats;
    indexed_ = true;
    identityReady_ = false;
    wereadInstalled_ = weread::installed();
    forgotten_.clear();
    bookCount_ = head.bookCount;
    nextFirstSeen_ = head.nextFirstSeen;
    indexSize_ = head.selfSize;
  }
  rebuildRows(reader.file);
  return true;
}

void LocalShelfSource::setFilter(const Filter filter) {
  if (filter == filter_) return;
  filter_ = filter;
  if (!indexed_) return;  // refresh() builds the rows
  IndexReader reader;
  if (reader.ok) rebuildRows(reader.file);
}

void LocalShelfSource::setQuery(const std::string& query) {
  if (query == query_) return;
  query_ = query;
  if (!indexed_) return;
  IndexReader reader;
  if (reader.ok) rebuildRows(reader.file);
}

bool LocalShelfSource::isComic(const size_t index) const {
  return index < rows_.size() && rows_[index] < kinds_.size() && kinds_[rows_[index]] == Comic;
}

void LocalShelfSource::setSort(const Sort sort) {
  if (sort == sort_) return;
  sort_ = sort;
  if (!indexed_) return;
  IndexReader reader;
  if (reader.ok) rebuildRows(reader.file);
}

void LocalShelfSource::forget(const std::string& path) {
  const uint16_t ordinal = ordinalOf(BookStatusStore::hashOf(path));
  if (ordinal == kNone) return;
  if (std::find(forgotten_.begin(), forgotten_.end(), ordinal) == forgotten_.end()) forgotten_.push_back(ordinal);
  rows_.erase(std::remove(rows_.begin(), rows_.end(), ordinal), rows_.end());
  window_.clear();
  windowFirst_ = 0;
  if (hasHero_ && hero_.sourceIndex == ordinal) hasHero_ = false;
  recent_.erase(std::remove_if(recent_.begin(), recent_.end(),
                               [ordinal](const ShelfItem& item) { return item.sourceIndex == ordinal; }),
                recent_.end());
}

bool LocalShelfSource::prepare(const size_t first, const size_t last) {
  IndexReader reader;
  if (!reader.ok) return false;
  window_.clear();
  window_.reserve(last - first);
  windowFirst_ = first;
  for (size_t row = first; row < last && row < rows_.size(); ++row) {
    window_.emplace_back();
    if (!materialize(reader.file, rows_[row], window_.back())) LOG_ERR("LIBIDX", "Row %u unreadable", unsigned(row));
  }
  return true;
}

std::unique_ptr<Activity> LocalShelfSource::open(const size_t index, GfxRenderer&, MappedInputManager&) {
  const ShelfItem* book = item(index);
  if (book && !book->path.empty()) openLocalBook(book->path);
  return nullptr;
}

bool LocalShelfSource::remove(const size_t index) {
  const ShelfItem* book = item(index);
  if (!book || book->path.empty()) return false;
  const std::string path = book->path;
  if (!deleteBook(path)) return false;
  forget(path);
  return true;
}

bool LocalShelfSource::tag(const ShelfItem& item, ShelfTag& out) const {
  if (item.sourceIndex >= states_.size() || static_cast<ReadState>(states_[item.sourceIndex]) != ReadState::Finished)
    return false;
  snprintf(out.label, sizeof(out.label), "%s", tr(STR_BOBOREAD_FINISHED));
  out.solid = false;
  return true;
}

bool LocalShelfSource::progressLabel(const ShelfItem& item, char* out, const size_t size) const {
  if (item.sourceIndex < states_.size() && static_cast<ReadState>(states_[item.sourceIndex]) != ReadState::Reading)
    return false;
  return ShelfSource::progressLabel(item, out, size);
}

bool LocalShelfSource::describe(const std::string& path, BookInfo& out) {
  out = BookInfo{};
  if (!bookPathAvailable(path)) return false;
  out.path = path;
  out.plainText = plainTextName(path);
  bool folder = false;
  {
    bobo::storage::File file = bobo::storage::open(path.c_str());
    if (!file) return false;
    folder = file.isDirectory();
    out.addedFat = file.modificationTime();
    if (!folder) out.fileSize = static_cast<uint32_t>(file.fileSize());
  }
  // A folder is a book only as an image folder (lib/Comic), sized as the index sizes it.
  if (folder && (out.fileSize = comics::folderIdentitySize(path)) == 0) return false;
  const uint64_t hash = BookStatusStore::hashOf(path);
  {
    IndexReader reader;
    library::BookIdentity book{hash, out.fileSize};
    uint16_t row = kNone;
    if (reader.ok && reader.file.recentRowsFor(&book, 1, &row) && row != kNone) {
      const uint16_t ordinal = reader.file.ordinalForRow(library::SortOrder::RecentAsc, row);
      library::ClixRecord record;
      std::string text;
      if (ordinal != kNone && reader.file.readRecord(ordinal, record)) {
        out.indexed = true;
        if (reader.file.readTitle(record, text)) out.title = text;
        if (reader.file.readAuthor(record, text)) out.author = text;
        if (record.modificationTime) out.addedFat = record.modificationTime;
      }
    }
  }
  if (out.title.empty()) {
    const size_t slash = path.find_last_of('/');
    out.title = FsHelpers::getFileNameWithoutExtension(slash == std::string::npos ? path : path.substr(slash + 1));
  }
  out.engineFile = !folder && apps::engines::engineOnly(apps::engines::formatOf(path));
  out.permille = out.engineFile ? engineProgress(path) : progressFor(path);
  auto& store = BookStatusStore::instance();
  store.setProgress(hash, out.fileSize, out.permille);
  BookStatusStore::Entry entry;
  if (store.find(hash, entry)) {
    out.lastOpened = entry.lastOpened;
    out.state = BookStatusStore::stateOf(entry);
  }
  return true;
}

void LocalShelfSource::missingCovers(std::vector<std::pair<std::string, std::string>>& out) const {
  out.clear();
  const auto add = [&out](const ShelfItem& book) {
    if (book.coverBmpPath.empty() && !(book.flags & (kShelfPlainText | kShelfEngineFile)) && !book.path.empty() &&
        std::none_of(out.begin(), out.end(), [&book](const auto& p) { return p.first == book.path; }))
      out.emplace_back(book.path, coverPathFor(book.path));
  };
  // CLX1 indexes books, not directory navigation rows. An indexed image
  // folder is a comic and gets the same thumbnail request as an archive.
  for (const auto& book : window_) add(book);
  if (hasHero_) add(hero_);
  for (const auto& book : recent_) add(book);
}

// TXT, Markdown and EPUBs without cover art: CrossPoint's default cover.
void LocalShelfSource::drawPlaceholder(const GfxRenderer& renderer, const ShelfItem&, const Rect& b) const {
  BaseTheme::drawCoverPlaceholder(renderer, b);
}

}  // namespace reading
