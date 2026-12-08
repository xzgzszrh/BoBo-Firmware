#pragma once

#include <bobo/text.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "Epub/BookMetadataCache.h"
#include "Epub/PublisherFont.h"
#include "Epub/css/CssParser.h"

class ZipFile;

class Epub {
  // the ncx file (EPUB 2)
  std::string tocNcxItem;
  // the nav file (EPUB 3)
  std::string tocNavItem;
  // where is the EPUBfile?
  std::string filepath;
  std::string wereadBookId;
  bool nativeChapters = false;
  // .txt / .md read through lib/Txt: virtual chapters converted to XHTML on demand.
  bool plainText = false;
  std::string nativeItemPath(const std::string& href) const;
  // the base path for items in the EPUB file
  std::string contentBasePath;
  // Uniq cache key based on filepath
  std::string cachePath;
  // Spine and TOC cache
  std::unique_ptr<BookMetadataCache> bookMetadataCache;
  // CSS parser for styling
  std::unique_ptr<CssParser> cssParser;
  // CSS files
  std::vector<std::string> cssFiles;
  // resolveHrefToSpineIndex(): (hash of the spine item's path, index) and (hash of its file name, index),
  // sorted, built on the first lookup. Each tapped link used to read every spine record from the card
  // (about 5000 SD calls in a book of a thousand files).
  mutable std::vector<std::pair<uint32_t, int16_t>> hrefIndex_;
  mutable std::vector<std::pair<uint32_t, int16_t>> nameIndex_;
  void buildHrefIndex() const;

  bool findContentOpfFile(std::string* contentOpfFile, ZipFile* sharedZip = nullptr) const;
  bool parseContentOpf(BookMetadataCache::BookMetadata& bookMetadata, bool writeSpineEntries = true,
                       bool metadataOnly = false, ZipFile* sharedZip = nullptr);
  bool generateThumbBmpForCover(int height, const std::string& coverImageHref) const;
  bool parseTocNcxFile() const;
  bool parseTocNavFile() const;
  void discoverCssFilesFromZip();
  CssParser::ParseResult parseCssFiles(CssParser::CacheStatus existingCacheStatus) const;
  bool loadPlainText(bool buildIfMissing, bool skipLoadingCss);
  bool buildPlainTextMetadata();

 public:
  bool isPlainText() const { return plainText; }
  bool usesNativeChapters() const { return nativeChapters; }
  std::string nativeSourcePath(const std::string& href) const { return nativeItemPath(href); }
  explicit Epub(std::string filepath, const std::string& cacheDir);
  ~Epub() = default;
  std::string& getBasePath() { return contentBasePath; }
  bool load(bool buildIfMissing = true, bool skipLoadingCss = false);
  bool loadMetadata(std::string& title, std::string& author);
  bool clearCache() const;
  void setupCacheDir() const;
  const std::string& getCachePath() const;
  const std::string& getPath() const;
  const std::string& getTitle() const;
  const std::string& getAuthor() const;
  const std::string& getLanguage() const;
  std::string getCoverBmpPath(bool cropped = false, bool originalThresholds = false) const;
  bool generateCoverBmp(bool cropped = false, bool originalThresholds = false) const;
  std::string getThumbBmpPath() const;
  std::string getThumbBmpPath(int height) const;
  bool generateThumbBmp(int height) const;
  // Locate the cover without building spine, TOC, or reading caches.
  bool generateThumbBmpFromSource(int height);
  // Offline thumbnail worker: scoped, extracted image or an existing source.
  bool withCoverImage(const std::function<bool(const std::string&)>& use);
  // The package's dc:description as plain text (tags dropped, common entities
  // decoded, whitespace collapsed); empty when there is none. Reads the OPF
  // metadata only, never builds a cache. False when the book cannot be read.
  bool readDescription(std::string& out);
  uint8_t* readItemContentsToBytes(const std::string& itemHref, size_t* size = nullptr,
                                   bool trailingNullByte = false) const;
  bool readItemContentsToStream(const std::string& itemHref, Print& out, size_t chunkSize,
                                bool allowEarlyStop = false) const;
  // Extract an item to a file on SD. On failure the partial file is removed.
  bool extractItemToFile(const std::string& itemHref, const std::string& destPath) const;
  bool getItemSize(const std::string& itemHref, size_t* size) const;
  BookMetadataCache::SpineEntry getSpineItem(int spineIndex) const;
  BookMetadataCache::TocEntry getTocItem(int tocIndex) const;
  int getSpineItemsCount() const;
  int getTocItemsCount() const;
  int getSpineIndexForTocIndex(int tocIndex) const;
  int getTocIndexForSpineIndex(int spineIndex) const;
  size_t getCumulativeSpineItemSize(int spineIndex) const;
  int getSpineIndexForTextReference() const;

  size_t getBookSize() const;
  float calculateProgress(int currentSpineIndex, float currentSpineRead) const;
  CssParser* getCssParser() const { return cssParser.get(); }
  int resolveHrefToSpineIndex(const std::string& href) const;
  // 使用出版方字体 (Epub/PublisherFont.cpp): the embedded font the body text is set in, its TrueType files
  // de-obfuscated into <cache>/pubfont (Ready), or why there is none. The result is kept in the cache; without
  // one, !allowWork answers Unknown, and the work calls beforeExtract (once) just before it writes font files.
  // After load().
  pubfont::Result publisherFont(bool allowWork, const std::function<void()>& beforeExtract = {}) const;
};
