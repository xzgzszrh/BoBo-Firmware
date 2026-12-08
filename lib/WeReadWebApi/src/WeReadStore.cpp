#include "WeReadStore.h"

#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>

#include "../../../src/util/StringUtils.h"

namespace WeReadStore {
namespace {

struct IndexHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t recordSize;
  uint32_t count;
};
static_assert(sizeof(IndexHeader) == 12);

struct ShelfSortKey {
  uint32_t readUpdateTime;
  uint32_t sourceIndex;
};
static_assert(sizeof(ShelfSortKey) == 8);

bool shelfSortKeyBefore(const ShelfSortKey& left, const ShelfSortKey& right) {
  if (left.readUpdateTime != right.readUpdateTime) return left.readUpdateTime > right.readUpdateTime;
  return left.sourceIndex < right.sourceIndex;
}

bool readShelfUpdateTime(bobo::storage::File& file, const uint32_t index, uint32_t& readUpdateTime) {
  const uint64_t offset =
      sizeof(IndexHeader) + static_cast<uint64_t>(index) * sizeof(ShelfRecord) + offsetof(ShelfRecord, readUpdateTime);
  return file.seek64(offset) &&
         file.read(&readUpdateTime, sizeof(readUpdateTime)) == static_cast<int>(sizeof(readUpdateTime));
}

bool rewriteShelf(bobo::storage::File& source, const uint32_t count, const ShelfSortKey* keys, const uint32_t keyCount,
                  IndexWriter& writer) {
  if (!writer.begin(kShelfPath, kShelfMagic, sizeof(ShelfRecord))) return false;

  ShelfRecord record;
  for (uint32_t i = 0; i < keyCount; ++i) {
    if (!readShelfRecord(source, keys[i].sourceIndex, record) || !writer.append(&record)) {
      writer.abort();
      return false;
    }
  }
  if (keyCount == count) return true;

  for (uint32_t sourceIndex = 0; sourceIndex < count; ++sourceIndex) {
    bool inRecentHead = false;
    for (uint32_t i = 0; i < keyCount; ++i) {
      if (keys[i].sourceIndex == sourceIndex) {
        inRecentHead = true;
        break;
      }
    }
    if (inRecentHead) continue;
    if (!readShelfRecord(source, sourceIndex, record) || !writer.append(&record)) {
      writer.abort();
      return false;
    }
  }
  return true;
}

ShelfSortResult sortRecentShelfHead(bobo::storage::File& source, const uint32_t count, IndexWriter& writer) {
  const uint32_t keyCount = std::min(count, kRecentShelfWindow);
  // Fixed 160-byte stack workspace; unlike the full sort it cannot fragment
  // the heap or fail under memory pressure.
  std::array<ShelfSortKey, kRecentShelfWindow> keys{};

  uint32_t used = 0;
  for (uint32_t sourceIndex = 0; sourceIndex < count; ++sourceIndex) {
    uint32_t readUpdateTime = 0;
    if (!readShelfUpdateTime(source, sourceIndex, readUpdateTime)) return ShelfSortResult::StorageError;
    const ShelfSortKey candidate{readUpdateTime, sourceIndex};
    if (used == keyCount && !shelfSortKeyBefore(candidate, keys[used - 1])) continue;

    uint32_t position = used < keyCount ? used++ : used - 1;
    while (position > 0 && shelfSortKeyBefore(candidate, keys[position - 1])) {
      if (position < keyCount) keys[position] = keys[position - 1];
      --position;
    }
    keys[position] = candidate;
  }

  bool alreadyAtHead = true;
  for (uint32_t i = 0; i < keyCount; ++i) alreadyAtHead &= keys[i].sourceIndex == i;
  if (alreadyAtHead) return ShelfSortResult::Degraded;

  return rewriteShelf(source, count, keys.data(), keyCount, writer) ? ShelfSortResult::Degraded
                                                                    : ShelfSortResult::StorageError;
}

bool validateIndexHeader(bobo::storage::File& file, const uint32_t magic, const uint16_t recordSize, uint32_t& count) {
  count = 0;
  IndexHeader header{};
  if (!file.seek(0) || file.read(&header, sizeof(header)) != static_cast<int>(sizeof(header)) ||
      header.magic != magic || header.version != kIndexVersion || header.recordSize != recordSize) {
    return false;
  }
  const uint64_t expectedSize =
      static_cast<uint64_t>(sizeof(IndexHeader)) + static_cast<uint64_t>(header.count) * header.recordSize;
  if (file.fileSize64() != expectedSize) return false;
  count = header.count;
  return true;
}

bool readIndexHeader(const char* path, const uint32_t magic, const uint16_t recordSize, bobo::storage::File& file,
                     uint32_t& count) {
  return bobo::storage::openFileForRead("WR", path, file) && validateIndexHeader(file, magic, recordSize, count);
}

bool readRecord(bobo::storage::File& file, const uint32_t index, const uint16_t recordSize, void* record) {
  const uint64_t offset = sizeof(IndexHeader) + static_cast<uint64_t>(index) * recordSize;
  return offset <= SIZE_MAX && file.seek(static_cast<size_t>(offset)) &&
         file.read(record, recordSize) == static_cast<int>(recordSize);
}

bool writeRecord(bobo::storage::File& file, const uint32_t count, const uint32_t index, const uint16_t recordSize,
                 const void* record) {
  if (!file.isOpen() || index >= count) return false;
  const uint64_t offset = sizeof(IndexHeader) + static_cast<uint64_t>(index) * recordSize;
  return offset <= SIZE_MAX && file.seek(static_cast<size_t>(offset)) && file.write(record, recordSize) == recordSize;
}

bool boundedString(const char* value, const size_t capacity) { return memchr(value, '\0', capacity) != nullptr; }

bool validBookDetailHeader(const BookDetailHeader& header) {
  static constexpr uint16_t kKnownFlags = kBookDetailIntroTruncated;
  if (header.magic != kBookDetailMagic || header.version != kBookDetailVersion ||
      header.headerSize != sizeof(BookDetailHeader) || header.introLength > kMaxBookIntroBytes ||
      (header.flags & ~kKnownFlags) != 0 || !boundedString(header.title, sizeof(header.title)) ||
      !boundedString(header.author, sizeof(header.author)) ||
      !boundedString(header.publisher, sizeof(header.publisher)) ||
      !boundedString(header.category, sizeof(header.category)) ||
      !boundedString(header.coverUrl, sizeof(header.coverUrl))) {
    return false;
  }
  return std::all_of(header.reserved, header.reserved + sizeof(header.reserved),
                     [](const uint8_t byte) { return byte == 0; });
}

}  // namespace

bool ensureRoot() { return bobo::storage::ensureDirectoryExists(sdpaths::kDataDir) && bobo::storage::ensureDirectoryExists(kRoot); }

bool IndexWriter::begin(const std::string& finalPath, const uint32_t magic, const uint16_t recordSize) {
  abort();
  finalPath_ = finalPath;
  tempPath_ = finalPath + ".part";
  magic_ = magic;
  recordSize_ = recordSize;
  count_ = 0;
  if (bobo::storage::exists(tempPath_.c_str())) bobo::storage::remove(tempPath_.c_str());
  if (!bobo::storage::openFileForWrite("WR", tempPath_, file_)) return false;
  const IndexHeader header{magic_, kIndexVersion, recordSize_, 0};
  active_ = file_.write(&header, sizeof(header)) == sizeof(header);
  if (!active_) abort();
  return active_;
}

bool IndexWriter::append(const void* record) {
  if (!active_ || !record || count_ == UINT32_MAX) return false;
  if (file_.write(record, recordSize_) != recordSize_) return false;
  ++count_;
  return true;
}

bool IndexWriter::finish() {
  if (!active_ || !file_.seek(offsetof(IndexHeader, count)) || file_.write(&count_, sizeof(count_)) != sizeof(count_)) {
    abort();
    return false;
  }
  file_.flush();
  file_.close();
  active_ = false;
  if (!atomicReplace(tempPath_, finalPath_)) {
    bobo::storage::remove(tempPath_.c_str());
    return false;
  }
  return true;
}

void IndexWriter::abort() {
  if (file_.isOpen()) file_.close();
  active_ = false;
  if (!tempPath_.empty() && bobo::storage::exists(tempPath_.c_str())) bobo::storage::remove(tempPath_.c_str());
  count_ = 0;
}

bool BookDetailWriter::begin(const std::string& bookDir) {
  abort();
  finalPath_ = detailPath(bookDir);
  partPath_ = finalPath_ + ".part";
  if (bobo::storage::exists(partPath_.c_str())) bobo::storage::remove(partPath_.c_str());
  if (!bobo::storage::openFileForWrite("WR", partPath_, file_)) return false;
  BookDetailHeader placeholder;
  if (file_.write(&placeholder, sizeof(placeholder)) != sizeof(placeholder)) {
    abort();
    return false;
  }
  introLength_ = 0;
  truncated_ = false;
  active_ = true;
  return true;
}

bool BookDetailWriter::appendIntro(const uint8_t* data, const size_t len) {
  if (!active_ || (!data && len != 0)) return false;
  if (truncated_ || len > kMaxBookIntroBytes - introLength_) {
    truncated_ = true;
    return true;
  }
  if (file_.write(data, len) != len) return false;
  introLength_ += static_cast<uint32_t>(len);
  return true;
}

bool BookDetailWriter::finish(BookDetailHeader header) {
  if (!active_) return false;
  header.introLength = introLength_;
  if (truncated_) header.flags |= kBookDetailIntroTruncated;
  if (!validBookDetailHeader(header) || !file_.seek(0) || file_.write(&header, sizeof(header)) != sizeof(header)) {
    abort();
    return false;
  }
  file_.flush();
  file_.close();
  active_ = false;
  if (!atomicReplace(partPath_, finalPath_)) {
    bobo::storage::remove(partPath_.c_str());
    return false;
  }
  return true;
}

void BookDetailWriter::abort() {
  if (file_.isOpen()) file_.close();
  active_ = false;
  introLength_ = 0;
  truncated_ = false;
  if (!partPath_.empty() && bobo::storage::exists(partPath_.c_str())) bobo::storage::remove(partPath_.c_str());
}

bool openShelf(bobo::storage::File& file, uint32_t& count) {
  return readIndexHeader(kShelfPath, kShelfMagic, sizeof(ShelfRecord), file, count);
}

ShelfSortResult sortShelfByRecent() {
  IndexWriter sorted;
  ShelfSortResult result = ShelfSortResult::Ok;
  {
    bobo::storage::File source;
    uint32_t count = 0;
    if (!openShelf(source, count)) return ShelfSortResult::StorageError;
    if (count < 2) return ShelfSortResult::Ok;

    if (count > kLargeShelfThreshold) {
      result = sortRecentShelfHead(source, count, sorted);
    } else {
      // Full sorting is capped at 4 KB by kLargeShelfThreshold. It stays off
      // the small task stack and is released before the function returns.
      auto keys = makeUniqueNoThrow<ShelfSortKey[]>(count);

      if (!keys) {
        LOG_ERR("WR", "OOM: shelf sort (%zu bytes); sorting recent head only",
                static_cast<size_t>(count) * sizeof(ShelfSortKey));
        result = sortRecentShelfHead(source, count, sorted);
      } else {
        bool alreadySorted = true;
        for (uint32_t i = 0; i < count; ++i) {
          if (!readShelfUpdateTime(source, i, keys[i].readUpdateTime)) return ShelfSortResult::StorageError;
          keys[i].sourceIndex = i;
          if (i > 0 && shelfSortKeyBefore(keys[i], keys[i - 1])) alreadySorted = false;
        }
        if (alreadySorted) return ShelfSortResult::Ok;

        ShelfSortKey* const begin = keys.get();
        std::sort(begin, begin + count, shelfSortKeyBefore);
        if (!rewriteShelf(source, count, keys.get(), count, sorted)) return ShelfSortResult::StorageError;
      }
    }
    if (sorted.count() == 0) return result;
  }
  return sorted.finish() ? result : ShelfSortResult::StorageError;
}

bool isBookOnShelf(const char* bookId) {
  if (!bookId || !bookId[0]) return false;
  bobo::storage::File shelf;
  uint32_t count = 0;
  if (!openShelf(shelf, count)) return false;
  ShelfRecord record;
  for (uint32_t i = 0; i < count; ++i) {
    if (readShelfRecord(shelf, i, record)) {
      if (strncmp(record.bookId, bookId, sizeof(record.bookId)) == 0) {
        return true;
      }
    }
  }
  return false;
}

bool addBookToShelf(const ShelfRecord& record) {
  if (!record.bookId[0]) return false;
  if (isBookOnShelf(record.bookId)) return true;

  ensureRoot();
  IndexWriter writer;
  if (!writer.begin(kShelfPath, kShelfMagic, sizeof(ShelfRecord))) {
    return false;
  }
  // Write the new book first
  if (!writer.append(&record)) {
    writer.abort();
    return false;
  }
  // Append existing books
  bobo::storage::File source;
  uint32_t count = 0;
  if (openShelf(source, count)) {
    for (uint32_t i = 0; i < count; ++i) {
      ShelfRecord existing;
      if (readShelfRecord(source, i, existing)) {
        if (!writer.append(&existing)) {
          writer.abort();
          return false;
        }
      }
    }
  }
  return writer.finish();
}

bool openToc(const std::string& path, bobo::storage::File& file, uint32_t& count) {
  return readIndexHeader(path.c_str(), kTocMagic, sizeof(TocRecord), file, count);
}

bool openImageIndex(const std::string& path, bobo::storage::File& file, uint32_t& count) {
  return readIndexHeader(path.c_str(), kImageMagic, sizeof(ImageRecord), file, count);
}

bool openImageWorkIndexForUpdate(const std::string& path, bobo::storage::File& file, uint32_t& count) {
  file = bobo::storage::open(path.c_str(), O_RDWR);
  return file.isOpen() && validateIndexHeader(file, kImageWorkMagic, sizeof(ImageWorkRecord), count);
}

bool openShelfForUpdate(bobo::storage::File& file, uint32_t& count) {
  file = bobo::storage::open(kShelfPath, O_RDWR);
  return file.isOpen() && validateIndexHeader(file, kShelfMagic, sizeof(ShelfRecord), count);
}

bool updateShelfRecord(bobo::storage::File& file, const uint32_t count, const uint32_t index, const ShelfRecord& record) {
  return writeRecord(file, count, index, sizeof(record), &record);
}

bool readShelfRecord(bobo::storage::File& file, const uint32_t index, ShelfRecord& record) {
  return readRecord(file, index, sizeof(record), &record);
}

bool readTocRecord(bobo::storage::File& file, const uint32_t index, TocRecord& record) {
  return readRecord(file, index, sizeof(record), &record);
}

bool readImageRecord(bobo::storage::File& file, const uint32_t index, ImageRecord& record) {
  return readRecord(file, index, sizeof(record), &record);
}

bool readImageWorkRecord(bobo::storage::File& file, const uint32_t index, ImageWorkRecord& record) {
  return readRecord(file, index, sizeof(record), &record);
}

bool updateImageWorkRecord(bobo::storage::File& file, const uint32_t count, const uint32_t index, const ImageWorkRecord& record) {
  return writeRecord(file, count, index, sizeof(record), &record);
}

std::string bookDirectory(const char* bookId) {
  return std::string(kRoot) + "/" + StringUtils::sanitizeFilename(bookId ? bookId : "", 56);
}

std::string tocPath(const char* bookId) { return bookDirectory(bookId) + "/toc.bin"; }

bool findTocIndex(const std::string& path, const char* chapterUid, uint32_t& index) {
  bobo::storage::File toc;
  uint32_t count = 0;
  auto entry = makeUniqueNoThrow<TocRecord>();
  if (!entry || !chapterUid || !openToc(path, toc, count)) return false;
  for (uint32_t i = 0; i < count; ++i)
    if (readTocRecord(toc, i, *entry) && !strcmp(entry->chapterUid, chapterUid)) {
      index = i;
      return true;
    }
  return false;
}

std::string chapterPath(const std::string& bookDir, const uint32_t chapterIndex) {
  char filename[40];
  snprintf(filename, sizeof(filename), "/chapters/%06u.xhtml", static_cast<unsigned>(chapterIndex));
  return bookDir + filename;
}

std::string privateChapterPath(const std::string& bookDir, uint32_t index) {
  char name[40];
  snprintf(name, sizeof(name), "/text/%04u/%06u.bwc", static_cast<unsigned>(index / 64), static_cast<unsigned>(index));
  return bookDir + name;
}
std::string readableChapterPath(const std::string& bookDir, uint32_t index) {
  return privateChapterPath(bookDir, index);
}
std::string nativeSourceChapterPath(const std::string& bookDir, uint32_t index) {
  const auto raw = privateChapterPath(bookDir, index) + ".raw.bwc";
  return bobo::storage::exists(raw.c_str()) ? raw : readableChapterPath(bookDir, index);
}
bool isPrivateChapterDownloaded(const char* id, uint32_t index) {
  const auto path = privateChapterPath(bookDirectory(id), index);
  bobo::storage::File marker;
  uint8_t version = 0;
  return bobo::storage::exists(path.c_str()) && bobo::storage::openFileForRead("WR", path + ".indexed", marker) &&
         marker.read(&version, 1) == 1 && version == 4;
}
bool preparePrivateReaderCache(const char* id, const std::string& cachePath, bool restoreLegacy) {
  const auto marker = cachePath + "/bobo-reader.v2";
  if (!restoreLegacy && bobo::storage::exists(marker.c_str())) return true;
  if (!bobo::storage::ensureDirectoryExists(cachePath.c_str())) return false;
  bobo::storage::File shelf;
  uint32_t count = 0;
  auto book = makeUniqueNoThrow<ShelfRecord>();
  if (book && openShelf(shelf, count))
    for (uint32_t i = 0; i < count; ++i) {
      if (!readShelfRecord(shelf, i, *book) || strcmp(book->bookId, id)) continue;
      const auto old = legacyBookPath(bookRecord(*book));
      const auto oldCache = sdpaths::epubCacheDir(old);
      const auto target = cachePath + "/progress.bin";
      if (restoreLegacy || !bobo::storage::exists(target.c_str())) {
        bobo::storage::File source, destination;
        uint8_t bytes[10];
        if (bobo::storage::exists((oldCache + "/progress.bin").c_str()) &&
            bobo::storage::openFileForRead("WR", oldCache + "/progress.bin", source)) {
          const auto length = source.size();
          if ((length == 4 || length == 6 || length == 10) && source.read(bytes, length) == length) {
            if (!bobo::storage::openFileForWrite("WR", target + ".part", destination) ||
                destination.write(bytes, length) != length)
              return false;
            destination.flush();
            destination.close();
            if (!atomicReplace(target + ".part", target)) return false;
          }
        }
      }
      break;
    }
  bobo::storage::removeDir((cachePath + "/html").c_str());
  bobo::storage::removeDir((cachePath + "/sections").c_str());
  bobo::storage::remove((cachePath + "/book.bin").c_str());
  return bobo::storage::writeFile(marker.c_str(), String("1"));
}
bool isBookComplete(const char* id) {
  uint32_t marker[2] = {};
  // One path walk: open() fails quietly when the marker is missing (the shelf asks this
  // of every visible book).
  bobo::storage::File file = bobo::storage::open((bookDirectory(id) + "/complete.bin").c_str());
  if (!file || file.read(marker, sizeof(marker)) != sizeof(marker)) return false;
  return marker[0] == 0x32435042 && marker[1] > 0;
}
bool markBookComplete(const char* id, uint32_t count, bool chaptersVerified) {
  if (!count) return false;
  if (!chaptersVerified)
    for (uint32_t i = 0; i < count; ++i)
      if (!isPrivateChapterDownloaded(id, i)) return false;
  const auto path = bookDirectory(id) + "/complete.bin";
  uint32_t marker[2] = {0x32435042, count};
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("WR", path + ".part", file) || file.write(marker, sizeof(marker)) != sizeof(marker))
    return false;
  file.flush();
  file.close();
  if (!atomicReplace(path + ".part", path)) return false;

  return true;
}

bool legacyBatchChapter(const std::string& bookDir, uint32_t fileIndex) {
  const auto path = chapterPath(bookDir, fileIndex);
  if (!bobo::storage::exists(path.c_str()) || bobo::storage::exists((path + ".indexed").c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("WR", path, file)) return false;
  char prefix[192] = {};
  const int got = file.read(reinterpret_cast<uint8_t*>(prefix), sizeof(prefix) - 1);
  return got > 0 && strstr(prefix, "<!DOCTYPE") != nullptr;
}
bool legacyPackagedBook(const std::string& bookDir) {
  BookOptions options;
  return (!loadBookOptions(bookDir, options) || !(options.reserved & 1)) && legacyBatchChapter(bookDir, 1);
}
uint32_t sourceChapterIndex(const std::string& bookDir, uint32_t tocIndex, const TocRecord& record) {
  if (legacyBatchChapter(bookDir, tocIndex) && record.chapterIdx != tocIndex &&
      legacyBatchChapter(bookDir, record.chapterIdx))
    return record.chapterIdx;
  return tocIndex;
}

std::string imageIndexPath(const std::string& bookDir, const uint32_t chapterIndex) {
  char filename[40];
  snprintf(filename, sizeof(filename), "/chapters/%06u.images", static_cast<unsigned>(chapterIndex));
  return bookDir + filename;
}

std::string imageWorkPath(const std::string& bookDir) { return bookDir + "/images.work"; }

std::string optionsPath(const std::string& bookDir) { return bookDir + "/options.bin"; }

std::string initialProgressPath(const char* bookId) { return bookDirectory(bookId) + "/initial-progress.bin"; }

std::string detailPath(const std::string& bookDir) { return bookDir + "/detail.bin"; }

std::string coverPath(const std::string& bookDir) {
  char name[32];
  snprintf(name, sizeof(name), "/cover.%dx%d.bmp", kCoverThumbWidth, kCoverThumbHeight);
  return bookDir + name;
}

std::string legacyCoverPath(const std::string& bookDir) { return bookDir + "/cover.v2.bmp"; }

namespace {
// Official-account books carry this bookId prefix in addition to type 3; the
// prefix alone is enough to recognise one even if the type field is missing
// from a future response shape.
constexpr const char* kOfficialAccountIdPrefix = "MP_WXS_";
// `type` values observed on a live shelf response.
constexpr uint32_t kBookTypeEbook = 0;
constexpr uint32_t kBookTypeOfficialAccount = 3;
}  // namespace

BookKind classifyBook(const char* bookId, const uint32_t type, const bool epubComics) {
  if (type == kBookTypeOfficialAccount) return BookKind::OfficialAccount;
  if (bookId && strncmp(bookId, kOfficialAccountIdPrefix, strlen(kOfficialAccountIdPrefix)) == 0) {
    return BookKind::OfficialAccount;
  }
  if (epubComics) return BookKind::Comic;
  if (type == kBookTypeEbook) return BookKind::Ebook;
  // An unfamiliar type stays readable rather than vanishing from the shelf:
  // the reader will report a real failure if it turns out not to be text.
  return BookKind::Unknown;
}

BookRecord bookRecord(const ShelfRecord& shelf) {
  BookRecord book;
  memcpy(book.bookId, shelf.bookId, sizeof(book.bookId));
  memcpy(book.title, shelf.title, sizeof(book.title));
  memcpy(book.author, shelf.author, sizeof(book.author));
  book.readUpdateTime = shelf.readUpdateTime;
  book.bookVersion = shelf.bookVersion;
  return book;
}

std::string legacyBookPath(const BookRecord& book) {
  const std::string title = StringUtils::sanitizeFilename(book.title, 80);
  const std::string id = StringUtils::sanitizeFilename(book.bookId, 40);
  return "/WeRead/" + title + "-" + id + ".epub";
}

std::string privateBookPath(const BookRecord& book) { return bookDirectory(book.bookId) + "/reader.bobo"; }
std::string finalBookPath(const BookRecord& book) {
  const auto path = privateBookPath(book);
  if (bobo::storage::exists(path.c_str())) return path;
  const auto legacy = legacyBookPath(book);
  return bobo::storage::exists(legacy.c_str()) ? legacy : path;
}
std::string finalBookPath(const ShelfRecord& book) { return finalBookPath(bookRecord(book)); }

bool saveBookPathMapping(const char* bookId, const std::string& path) {
  if (!bookId || !*bookId || strlen(bookId) > 63 || path.size() > 511) return false;
  const std::string directory = std::string(kRoot) + "/paths";
  if (!bobo::storage::ensureDirectoryExists(directory.c_str())) return false;
  const std::string final = directory + "/" + std::to_string(std::hash<std::string>{}(path)) + ".map";
  const std::string contents = std::string(bookId) + "\n" + path;
  return bobo::storage::writeFile((final + ".part").c_str(), String(contents.c_str())) &&
         atomicReplace(final + ".part", final);
}
bool findBookIdForPath(const std::string& path, char* bookId, const size_t bookIdSize) {
  if (!bookId || bookIdSize == 0) return false;
  bookId[0] = 0;
  constexpr std::string_view prefix = BOBO_SD_WEREAD_DIR "/", suffix = "/reader.bobo";
  if (path.starts_with(prefix) && path.ends_with(suffix) && path.size() > prefix.size() + suffix.size()) {
    const auto id = std::string_view(path).substr(prefix.size(), path.size() - prefix.size() - suffix.size());
    const bool safe =
        id.size() < 56 && id.size() < bookIdSize &&
        std::all_of(
            id.begin(), id.end(),
            [](char c) {
              return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            });
    if (safe) {
      memcpy(bookId, id.data(), id.size());
      bookId[id.size()] = 0;
      return true;
    }
  }
  // Every shelf book lives under one of these roots (finalBookPath / legacyBookPath),
  // so any other path (a local book) skips the shelf scan and its per-record SD probes.
  if (!path.starts_with("/WeRead/") && !path.starts_with(BOBO_SD_WEREAD_DIR "/")) return false;
  bobo::storage::File shelf;
  uint32_t count = 0;
  if (openShelf(shelf, count)) {
    auto record = makeUniqueNoThrow<ShelfRecord>();
    if (!record) return false;
    for (uint32_t i = 0; i < count; ++i) {
      if (!readShelfRecord(shelf, i, *record)) break;
      if (path != finalBookPath(*record) && path != legacyBookPath(bookRecord(*record))) continue;
      const size_t length = strnlen(record->bookId, sizeof(record->bookId));
      if (length >= bookIdSize || length == sizeof(record->bookId)) return false;
      memcpy(bookId, record->bookId, length + 1);
      return true;
    }
  }
  const std::string map = std::string(kRoot) + "/paths/" + std::to_string(std::hash<std::string>{}(path)) + ".map";
  std::string contents;
  if (!bobo::storage::readFileToString("WR", map, 768, contents)) return false;
  const auto newline = contents.find('\n');
  if (newline == std::string::npos || newline == 0 || newline >= bookIdSize || contents.substr(newline + 1) != path)
    return false;
  for (size_t i = 0; i < newline; ++i)
    if (!std::isalnum(static_cast<unsigned char>(contents[i])) && contents[i] != '_' && contents[i] != '-')
      return false;
  memcpy(bookId, contents.data(), newline);
  bookId[newline] = 0;
  return true;
}

bool parseGeneratedChapterHref(const std::string& href, uint32_t& tocIndex) {
  const size_t name = href.find_last_of('/');
  size_t cursor = name == std::string::npos ? 0 : name + 1;
  if (href.compare(cursor, 2, "ch") != 0) return false;
  cursor += 2;

  uint32_t value = 0;
  size_t digits = 0;
  while (cursor < href.size() && href[cursor] >= '0' && href[cursor] <= '9') {
    const uint32_t digit = static_cast<uint32_t>(href[cursor] - '0');
    if (value > (UINT32_MAX - digit) / 10) return false;
    value = value * 10 + digit;
    ++cursor;
    ++digits;
  }
  if (digits == 0 || href.compare(cursor, 6, ".xhtml") != 0 || cursor + 6 != href.size()) return false;
  tocIndex = value;
  return true;
}

bool isChapterDownloaded(const char* bookId, const uint32_t chapterIndex) {
  return bookId && bookId[0] && isPrivateChapterDownloaded(bookId, chapterIndex);
}

bool loadBookOptions(const std::string& bookDir, BookOptions& options) {
  options = {};
  const std::string path = optionsPath(bookDir);
  if (!bobo::storage::exists(path.c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("WR", path, file) || file.fileSize64() != sizeof(options) ||
      file.read(&options, sizeof(options)) != static_cast<int>(sizeof(options)) || options.magic != kBookOptionsMagic ||
      options.version != kBookOptionsVersion || (options.reserved & ~3U) != 0 ||
      (options.imagePolicy != ImagePolicy::Embed && options.imagePolicy != ImagePolicy::Exclude)) {
    options = {};
    return false;
  }
  return true;
}

bool saveBookOptions(const std::string& bookDir, const BookOptions& options) {
  if (options.magic != kBookOptionsMagic || options.version != kBookOptionsVersion || (options.reserved & ~3U) != 0 ||
      (options.imagePolicy != ImagePolicy::Embed && options.imagePolicy != ImagePolicy::Exclude)) {
    return false;
  }
  const std::string finalPath = optionsPath(bookDir);
  const std::string partPath = finalPath + ".part";
  if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
  bobo::storage::File file;
  if (!bobo::storage::openFileForWrite("WR", partPath, file) || file.write(&options, sizeof(options)) != sizeof(options)) {
    if (file.isOpen()) file.close();
    if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
    return false;
  }
  file.flush();
  file.close();
  return atomicReplace(partPath, finalPath);
}

bool openBookDetail(const std::string& bookDir, BookDetailHeader& header, bobo::storage::File& file) {
  header = {};
  if (!bobo::storage::openFileForRead("WR", detailPath(bookDir), file) ||
      file.read(&header, sizeof(header)) != static_cast<int>(sizeof(header)) || !validBookDetailHeader(header) ||
      file.fileSize64() != static_cast<uint64_t>(sizeof(header)) + header.introLength) {
    header = {};
    return false;
  }
  return true;
}

bool atomicReplace(const std::string& partPath, const std::string& finalPath) {
  const std::string backupPath = finalPath + ".bak";
  if (bobo::storage::exists(backupPath.c_str())) {
    if (bobo::storage::exists(finalPath.c_str())) {
      bobo::storage::remove(backupPath.c_str());
    } else if (!bobo::storage::rename(backupPath.c_str(), finalPath.c_str())) {
      return false;
    }
  }
  const bool hadFinal = bobo::storage::exists(finalPath.c_str());
  if (hadFinal && !bobo::storage::rename(finalPath.c_str(), backupPath.c_str())) return false;
  if (!bobo::storage::rename(partPath.c_str(), finalPath.c_str())) {
    if (hadFinal) bobo::storage::rename(backupPath.c_str(), finalPath.c_str());
    return false;
  }
  if (hadFinal) bobo::storage::remove(backupPath.c_str());
  return true;
}

}  // namespace WeReadStore
