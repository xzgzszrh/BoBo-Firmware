#pragma once

#include <bobo/storage.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace WeReadBrowse {

enum class Kind : uint8_t {
  PopularHighlights,
  MyHighlights,
  PopularReviews,
};

constexpr size_t kKindCount = 3;
constexpr uint32_t kPageMagic = 0x31425257;  // WRB1
constexpr uint16_t kPageVersion = 1;
constexpr uint32_t kCacheMagic = 0x31435257;  // WRC1
constexpr uint16_t kCacheVersion = 1;
constexpr uint16_t kCacheManifestSize = 100;
constexpr uint32_t kMaxRecords = 4096;
constexpr uint32_t kMaxCachedReviews = 50;
constexpr uint16_t kPageResponseTruncated = 1U << 0;
constexpr uint16_t kPageHasMore = 1U << 1;
constexpr uint16_t kCacheReviewsLimited = 1U << 0;

struct PageHeader {
  uint64_t nextSyncKey = 0;
  uint32_t magic = kPageMagic;
  uint32_t count = 0;
  uint32_t textBytes = 0;
  uint32_t nextMaxIdx = 0;
  uint16_t version = kPageVersion;
  uint16_t recordSize = 0;
  uint16_t flags = 0;
  Kind kind = Kind::PopularHighlights;
  uint8_t reserved = 0;
};
static_assert(sizeof(PageHeader) == 32);

struct Record {
  uint32_t textOffset = 0;
  uint32_t textLength = 0;
  uint32_t heat = 0;
  uint32_t createTime = 0;
  uint32_t idx = 0;
  uint16_t rating = 0;
  uint16_t flags = 0;
  char chapterUid[64] = {};
  char chapter[128] = {};
  char author[96] = {};
};
static_assert(sizeof(Record) == 312);

struct CacheManifest {
  uint32_t magic = kCacheMagic;
  uint16_t version = kCacheVersion;
  uint16_t size = kCacheManifestSize;
  char ownerVid[64] = {};
  uint32_t pageCounts[kKindCount] = {};
  uint32_t recordCounts[kKindCount] = {};
  uint16_t flags = 0;
  uint8_t activeSlot = 0;
  uint8_t reserved = 0;
};
static_assert(sizeof(CacheManifest) == 100);

constexpr size_t kindIndex(const Kind kind) { return static_cast<size_t>(kind); }

std::string indexPath(const char* bookId, uint8_t slot, Kind kind, uint32_t page);
std::string textPath(const char* bookId, uint8_t slot, Kind kind, uint32_t page);
bool loadCache(const char* bookId, const char* ownerVid, CacheManifest& manifest);
bool beginCache(const char* bookId, const char* ownerVid, CacheManifest& manifest);
void abortCache(const char* bookId, uint8_t slot);
bool clearAllCaches();
bool openPage(const char* bookId, const CacheManifest& manifest, Kind kind, uint32_t page, PageHeader& header,
              bobo::storage::File& index, bobo::storage::File& text);

}  // namespace WeReadBrowse
