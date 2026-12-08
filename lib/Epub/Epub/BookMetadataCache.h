#pragma once

#include <BufferedFile.h>
#include <HalMemory.h>
#include <bobo/storage.h>

#include <algorithm>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class BookMetadataCache {
 public:
  struct BookMetadata {
    std::string title;
    std::string author;
    std::string language;
    std::string coverItemHref;
    std::string description;  // package metadata only (Epub::readDescription); not in book.bin
    std::string textReferenceHref;
  };

  struct SpineEntry {
    std::string href;
    uint32_t cumulativeSize;
    int16_t tocIndex;

    SpineEntry() : cumulativeSize(0), tocIndex(-1) {}
    SpineEntry(std::string href, const uint32_t cumulativeSize, const int16_t tocIndex)
        : href(std::move(href)), cumulativeSize(cumulativeSize), tocIndex(tocIndex) {}
  };

  struct TocEntry {
    std::string title;
    std::string href;
    std::string anchor;
    uint8_t level;
    int16_t spineIndex;

    TocEntry() : level(0), spineIndex(-1) {}
    TocEntry(std::string title, std::string href, std::string anchor, const uint8_t level, const int16_t spineIndex)
        : title(std::move(title)),
          href(std::move(href)),
          anchor(std::move(anchor)),
          level(level),
          spineIndex(spineIndex) {}
  };

 private:
  std::string cachePath;
  uint32_t lutOffset;
  uint16_t spineCount;
  uint16_t tocCount;
  bool loaded;
  bool buildMode;
  // The caller sized every spine entry and addresses TOC entries by spine index
  // (plain-text books): buildBookBin skips the ZIP size lookup.
  bool spineSizesProvided = false;

  bobo::storage::File bookFile;
  // Temp file handles during build
  bobo::storage::File spineFile;
  bobo::storage::File tocFile;
  // Buffers the per-entry tmp-file writes during the OPF/TOC passes: those
  // writes interleave with zip-inflate SD reads, and unbuffered they thrash
  // SdFat's shared sector cache (one 512B transaction per 4-byte pod). One
  // wrapper serves whichever pass is active (spine, then toc).
  std::unique_ptr<serialization::BufferedFileWriter> passOut;

  // Cumulative spine sizes, cached in RAM at load() so progress/percent lookups are
  // O(1) instead of 2 seeks + a heap-allocating SpineEntry read per access (4 bytes
  // per spine item; <1KB for typical books).
  HalMemory::PsramBuffer cumulativePsram_;
  std::unique_ptr<uint32_t[]> cumulativeInternal_;
  uint32_t* cumulativeData_ = nullptr;
  size_t cumulativeCount_ = 0;

  // Index for fast href→spineIndex lookup (used only for large EPUBs)
  struct SpineHrefIndexEntry {
    uint64_t hrefHash;  // FNV-1a 64-bit hash
    uint16_t hrefLen;   // length for collision reduction
    int16_t spineIndex;
  };
  std::deque<SpineHrefIndexEntry> spineHrefIndex;
  bool useSpineHrefIndex = false;

  // Spine size from which the TOC -> spine mapping uses the hashed href index and spine sizes come
  // from one batched central-directory scan. 0: always. Below it each TOC entry re-read the spine
  // file from the start (O(spine x TOC) small SD reads: 150-250 chapters with 400-600 TOC entries
  // were tens of thousands of reads) and each spine item scanned the ZIP directory on its own. The
  // index costs 16 B per spine item.
  static constexpr uint16_t LARGE_SPINE_THRESHOLD = 0;

  // FNV-1a 64-bit hash function
  static uint64_t fnvHash64(const std::string& s) {
    uint64_t hash = 14695981039346656037ull;
    for (char c : s) {
      hash ^= static_cast<uint8_t>(c);
      hash *= 1099511628211ull;
    }
    return hash;
  }

  uint32_t writeSpineEntry(bobo::storage::File& file, const SpineEntry& entry) const;
  uint32_t writeTocEntry(bobo::storage::File& file, const TocEntry& entry) const;
  SpineEntry readSpineEntry(bobo::storage::File& file) const;
  TocEntry readTocEntry(bobo::storage::File& file) const;

 public:
  BookMetadata coreMetadata;

  explicit BookMetadataCache(std::string cachePath)
      : cachePath(std::move(cachePath)), lutOffset(0), spineCount(0), tocCount(0), loaded(false), buildMode(false) {}
  ~BookMetadataCache() = default;

  // Building phase (stream to disk immediately)
  bool beginWrite();
  bool beginContentOpfPass();
  void createSpineEntry(const std::string& href);
  // Spine entry whose uncompressed size the caller already knows (no ZIP behind it).
  void createSpineEntryWithSize(const std::string& href, uint32_t itemSize);
  bool endContentOpfPass();
  bool beginTocPass();
  void createTocEntry(const std::string& title, const std::string& href, const std::string& anchor, uint8_t level);
  // TOC entry for a known spine index, without the href lookup.
  void createTocEntryForSpine(const std::string& title, const std::string& href, uint8_t level, int16_t spineIndex);
  bool endTocPass();
  bool endWrite();
  bool cleanupTmpFiles() const;

  // Post-processing to update mappings and sizes
  bool buildBookBin(const std::string& epubPath, const BookMetadata& metadata);

  // Reading phase (read mode)
  bool load();
  SpineEntry getSpineEntry(int index);
  TocEntry getTocEntry(int index);
  // Cumulative byte size up to and including the given spine item (0 if out of range
  // or not loaded). Backed by the in-RAM cumulativeSizes cache populated in load().
  uint32_t getCumulativeSize(int index) const;
  int getSpineCount() const { return spineCount; }
  int getTocCount() const { return tocCount; }
  bool isLoaded() const { return loaded; }
};
