#include "WeReadBrowse.h"

#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "../../../src/util/StringUtils.h"
#include "WeReadStore.h"

namespace WeReadBrowse {
namespace {

constexpr char kCacheRoot[] = BOBO_SD_WEREAD_DIR "/browse-cache";

const char* kindName(const Kind kind) {
  switch (kind) {
    case Kind::PopularHighlights:
      return "popular-highlights";
    case Kind::MyHighlights:
      return "my-highlights";
    case Kind::PopularReviews:
      return "popular-reviews";
  }
  return "unknown";
}

std::string bookCacheDirectory(const char* bookId) {
  return std::string(kCacheRoot) + "/" + StringUtils::sanitizeFilename(bookId ? bookId : "", 56);
}

std::string slotDirectory(const char* bookId, const uint8_t slot) {
  return bookCacheDirectory(bookId) + (slot == 0 ? "/slot0" : "/slot1");
}

std::string manifestPath(const char* bookId) { return bookCacheDirectory(bookId) + "/cache.bin"; }

bool makePath(const char* bookId, const uint8_t slot, const Kind kind, const uint32_t page, const char* extension,
              char* output, const size_t outputSize) {
  if (!bookId || !bookId[0] || slot > 1) return false;
  const std::string directory = slotDirectory(bookId, slot);
  const int length = snprintf(output, outputSize, "%s/%s-%06u.%s", directory.c_str(), kindName(kind),
                              static_cast<unsigned>(page), extension);
  return length > 0 && static_cast<size_t>(length) < outputSize;
}

bool boundedString(const char* value, const size_t capacity) { return memchr(value, '\0', capacity) != nullptr; }

bool validKind(const Kind kind) {
  switch (kind) {
    case Kind::PopularHighlights:
    case Kind::MyHighlights:
    case Kind::PopularReviews:
      return true;
  }
  return false;
}

}  // namespace

std::string indexPath(const char* bookId, const uint8_t slot, const Kind kind, const uint32_t page) {
  char path[192] = {};
  return makePath(bookId, slot, kind, page, "idx", path, sizeof(path)) ? path : "";
}

std::string textPath(const char* bookId, const uint8_t slot, const Kind kind, const uint32_t page) {
  char path[192] = {};
  return makePath(bookId, slot, kind, page, "txt", path, sizeof(path)) ? path : "";
}

bool openPage(const char* bookId, const CacheManifest& manifest, const Kind kind, const uint32_t page,
              PageHeader& header, bobo::storage::File& index, bobo::storage::File& text) {
  header = {};
  if (!validKind(kind) || manifest.activeSlot > 1 || page >= manifest.pageCounts[kindIndex(kind)]) return false;
  static constexpr uint16_t kKnownPageFlags = kPageResponseTruncated | kPageHasMore;
  if (!bobo::storage::openFileForRead("WR", indexPath(bookId, manifest.activeSlot, kind, page), index) ||
      index.read(&header, sizeof(header)) != static_cast<int>(sizeof(header)) || header.magic != kPageMagic ||
      header.version != kPageVersion || header.recordSize != sizeof(Record) || header.kind != kind ||
      header.count > kMaxRecords || (header.flags & ~kKnownPageFlags) != 0 || header.reserved != 0 ||
      index.fileSize64() != sizeof(PageHeader) + static_cast<uint64_t>(header.count) * sizeof(Record) ||
      !bobo::storage::openFileForRead("WR", textPath(bookId, manifest.activeSlot, kind, page), text) ||
      text.fileSize64() != header.textBytes) {
    return false;
  }
  return true;
}

namespace {

bool validateCache(const char* bookId, const char* ownerVid, const CacheManifest& manifest) {
  static constexpr uint16_t kKnownCacheFlags = kCacheReviewsLimited;
  if (!bookId || !bookId[0] || !ownerVid || !ownerVid[0] || manifest.magic != kCacheMagic ||
      manifest.version != kCacheVersion || manifest.size != sizeof(CacheManifest) || manifest.activeSlot > 1 ||
      (manifest.flags & ~kKnownCacheFlags) != 0 || manifest.reserved != 0 ||
      !boundedString(manifest.ownerVid, sizeof(manifest.ownerVid)) || strcmp(manifest.ownerVid, ownerVid) != 0 ||
      manifest.pageCounts[kindIndex(Kind::PopularHighlights)] != 1 ||
      manifest.pageCounts[kindIndex(Kind::MyHighlights)] != 1 ||
      manifest.pageCounts[kindIndex(Kind::PopularReviews)] == 0 ||
      manifest.pageCounts[kindIndex(Kind::PopularReviews)] > kMaxCachedReviews ||
      manifest.recordCounts[kindIndex(Kind::PopularHighlights)] > kMaxRecords ||
      manifest.recordCounts[kindIndex(Kind::MyHighlights)] > kMaxRecords ||
      manifest.recordCounts[kindIndex(Kind::PopularReviews)] > kMaxCachedReviews ||
      ((manifest.flags & kCacheReviewsLimited) != 0 &&
       manifest.recordCounts[kindIndex(Kind::PopularReviews)] != kMaxCachedReviews)) {
    return false;
  }

  static constexpr Kind kKinds[] = {Kind::PopularHighlights, Kind::MyHighlights, Kind::PopularReviews};
  return std::all_of(kKinds, kKinds + kKindCount, [&](const Kind kind) {
    uint32_t records = 0;
    for (uint32_t page = 0; page < manifest.pageCounts[kindIndex(kind)]; ++page) {
      PageHeader header;
      bobo::storage::File index;
      bobo::storage::File text;
      if (!openPage(bookId, manifest, kind, page, header, index, text) || records > UINT32_MAX - header.count) {
        return false;
      }
      records += header.count;
    }
    return records == manifest.recordCounts[kindIndex(kind)];
  });
}

bool readManifest(const char* bookId, const char* ownerVid, const std::string& path, CacheManifest& manifest) {
  manifest = {};
  bobo::storage::File file;
  return bobo::storage::openFileForRead("WR", path, file) && file.fileSize64() == sizeof(manifest) &&
         file.read(&manifest, sizeof(manifest)) == static_cast<int>(sizeof(manifest)) &&
         validateCache(bookId, ownerVid, manifest);
}

}  // namespace

bool loadCache(const char* bookId, const char* ownerVid, CacheManifest& manifest) {
  manifest = {};
  const std::string finalPath = manifestPath(bookId);
  const std::string backupPath = finalPath + ".bak";
  if (!bobo::storage::exists(finalPath.c_str()) && bobo::storage::exists(backupPath.c_str()) &&
      !bobo::storage::rename(backupPath.c_str(), finalPath.c_str())) {
    return false;
  }
  if (readManifest(bookId, ownerVid, finalPath, manifest)) {
    if (bobo::storage::exists(backupPath.c_str())) bobo::storage::remove(backupPath.c_str());
    return true;
  }
  if (!bobo::storage::exists(backupPath.c_str())) return false;
  if (bobo::storage::exists(finalPath.c_str()) && !bobo::storage::remove(finalPath.c_str())) return false;
  if (!bobo::storage::rename(backupPath.c_str(), finalPath.c_str())) return false;
  return readManifest(bookId, ownerVid, finalPath, manifest);
}

bool beginCache(const char* bookId, const char* ownerVid, CacheManifest& manifest) {
  if (!bookId || !bookId[0] || !ownerVid || !ownerVid[0] || strlen(ownerVid) >= sizeof(manifest.ownerVid) ||
      !WeReadStore::ensureRoot() || !bobo::storage::ensureDirectoryExists(kCacheRoot)) {
    return false;
  }
  CacheManifest current;
  const bool hasCurrent = loadCache(bookId, ownerVid, current);
  const std::string bookDirectory = bookCacheDirectory(bookId);
  if (!hasCurrent && bobo::storage::exists(bookDirectory.c_str()) && !bobo::storage::removeDir(bookDirectory.c_str())) return false;
  if (!bobo::storage::ensureDirectoryExists(bookDirectory.c_str())) return false;

  manifest = {};
  memcpy(manifest.ownerVid, ownerVid, strlen(ownerVid) + 1);
  manifest.activeSlot = hasCurrent ? static_cast<uint8_t>(1 - current.activeSlot) : 0;
  const std::string staging = slotDirectory(bookId, manifest.activeSlot);
  if (bobo::storage::exists(staging.c_str()) && !bobo::storage::removeDir(staging.c_str())) return false;
  return bobo::storage::ensureDirectoryExists(staging.c_str());
}

void abortCache(const char* bookId, const uint8_t slot) {
  if (!bookId || !bookId[0] || slot > 1) return;
  const std::string staging = slotDirectory(bookId, slot);
  if (bobo::storage::exists(staging.c_str())) bobo::storage::removeDir(staging.c_str());
  const std::string partPath = manifestPath(bookId) + ".part";
  if (bobo::storage::exists(partPath.c_str())) bobo::storage::remove(partPath.c_str());
}

bool clearAllCaches() {
  if (!bobo::storage::exists(kCacheRoot) || bobo::storage::removeDir(kCacheRoot)) return true;
  LOG_ERR("WR", "Failed to remove browse cache: %s", kCacheRoot);
  return false;
}

}  // namespace WeReadBrowse
