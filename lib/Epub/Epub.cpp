// Epub core: construction, cache load/build orchestration, item access (zip or
// WeRead native chapters) and spine/TOC queries. Package parsing
// (OPF/TOC/CSS) lives in EpubPackage.cpp, cover/thumbnail generation in
// EpubCover.cpp.
#include "Epub.h"

#include <FsHelpers.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <TxtBook.h>
#include <Utf8.h>
#include <WeReadPrivateCache.h>
#include <ZipFile.h>
#if defined(ENABLE_CHINESE_VERSION)
#include <WeReadStore.h>
#include "../../src/apps/WeReadInstall.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <bobo/time.h>
Epub::Epub(std::string filepath, const std::string& cacheDir) : filepath(std::move(filepath)) {
#if defined(ENABLE_CHINESE_VERSION)
  if (weread::installed() && (this->filepath.starts_with("/WeRead/") || this->filepath.starts_with(BOBO_SD_WEREAD_DIR "/"))) {
    char id[64] = {};
    if (WeReadStore::findBookIdForPath(this->filepath, id, sizeof(id))) {
      wereadBookId = id;
      WeReadStore::BookOptions options;
      nativeChapters = WeReadStore::loadBookOptions(WeReadStore::bookDirectory(id), options) && (options.reserved & 2);
    }
  }
#endif
  plainText = txt::isPlainTextBook(this->filepath);
  cachePath = cacheDir + "/epub_" + std::to_string(std::hash<std::string>{}(this->filepath));
}

std::string Epub::nativeItemPath(const std::string& href) const {
#if defined(ENABLE_CHINESE_VERSION)
  if (!nativeChapters || !weread::installed() || wereadBookId.empty()) return {};
  const auto dir = WeReadStore::bookDirectory(wereadBookId.c_str());
  uint32_t chapter = 0;
  if (WeReadStore::parseGeneratedChapterHref(href, chapter)) {
    const auto path = WeReadStore::readableChapterPath(dir, chapter);
    if (WeReadStore::isChapterDownloaded(wereadBookId.c_str(), chapter)) return path;
  }
  // Archive images and the images fetched for absolute <img src> URLs (native
  // chapters point at the CDN, e.g. https://res.weread.qq.com/wrepub/..._3.png)
  // are both stored by bare file name, without any query string, under images/.
  const auto slash = href.find_last_of('/');
  std::string name = href.substr(slash == std::string::npos ? 0 : slash + 1);
  name.resize(std::min(name.find('?'), name.size()));
  if (!name.empty() && (FsHelpers::hasPngExtension(name) || FsHelpers::hasJpgExtension(name))) {
    const auto path = dir + "/images/" + name;
    if (bobo::storage::exists((path + ".bwc").c_str())) return path + ".bwc";
    if (bobo::storage::exists(path.c_str())) return path;
  }
#endif
  return {};
}

// load in the meta data for the epub file
bool Epub::load(const bool buildIfMissing, const bool skipLoadingCss) {
  LOG_DBG("EBP", "Loading ePub: %s", filepath.c_str());

#if defined(ENABLE_CHINESE_VERSION)
  if (filepath.starts_with(BOBO_SD_WEREAD_DIR "/") && filepath.ends_with("/reader.bobo")) {
    if (!nativeChapters || !weread::installed() || !WeReadStore::preparePrivateReaderCache(wereadBookId.c_str(), cachePath)) return false;
    const auto weights = cachePath + "/native-weights.v1";
    if (!bobo::storage::exists(weights.c_str())) {
      const auto metadata = cachePath + "/book.bin";
      if (bobo::storage::exists(metadata.c_str()) && !bobo::storage::remove(metadata.c_str())) return false;
      if (!bobo::storage::writeFile(weights.c_str(), "1")) return false;
    }
  }
#endif

  // Initialize spine/TOC cache
  hrefIndex_.clear();
  nameIndex_.clear();
  bookMetadataCache = makeUniqueNoThrow<BookMetadataCache>(cachePath);
  // Always create CssParser - needed for inline style parsing even without CSS files
  cssParser = makeUniqueNoThrow<CssParser>(cachePath);
  if (!bookMetadataCache || !cssParser) {
    LOG_ERR("EBP", "OOM: metadata cache or CSS parser");
    return false;
  }
  if (plainText) return loadPlainText(buildIfMissing, skipLoadingCss);

  // Try to load existing cache first
  if (bookMetadataCache->load()) {
    if (!skipLoadingCss) {
      const CssParser::CacheStatus cacheStatus = cssParser->inspectCache();
      CssParser::CacheLoadResult cacheLoadResult = CssParser::CacheLoadResult::Invalid;
      if (cacheStatus == CssParser::CacheStatus::Complete) {
        cacheLoadResult = cssParser->loadFromCache();
      }

      if (cacheLoadResult == CssParser::CacheLoadResult::LowMemory) {
        LOG_ERR("EBP", "Insufficient heap to load CSS cache; keeping it for a later retry");
      } else if (cacheLoadResult != CssParser::CacheLoadResult::Complete) {
        LOG_DBG("EBP", "CSS cache missing, partial, or invalid; attempting to parse source stylesheets");
        if (cacheStatus == CssParser::CacheStatus::Invalid ||
            (cacheStatus == CssParser::CacheStatus::Complete &&
             cacheLoadResult == CssParser::CacheLoadResult::Invalid)) {
          cssParser->deleteCache();
        }

        BookMetadataCache::BookMetadata cachedMetadata = bookMetadataCache->coreMetadata;
        CssParser::ParseResult cssParseResult = CssParser::ParseResult::Error;
        if (!parseContentOpf(cachedMetadata, /*writeSpineEntries=*/false)) {
          LOG_ERR("EBP", "Could not parse content.opf from cached bookMetadata for CSS files");
        } else {
          discoverCssFilesFromZip();
          bookMetadataCache.reset();
          cssParseResult = parseCssFiles(cacheStatus);
        }
        bookMetadataCache.reset();
        bookMetadataCache = makeUniqueNoThrow<BookMetadataCache>(cachePath);
        if (!bookMetadataCache || !bookMetadataCache->load()) {
          LOG_ERR("EBP", "Failed to reload cache after CSS rebuild");
          return false;
        }
        const bool cssCacheChanged =
            cssParseResult == CssParser::ParseResult::Complete ||
            (cssParseResult == CssParser::ParseResult::Partial && cacheStatus != CssParser::CacheStatus::Partial);
        if (cssCacheChanged) {
          // The CSS cache changed, so section caches must use the same rule set.
          bobo::storage::removeDir((cachePath + "/sections").c_str());
        }
      }
    }
    // Release the resolved CSS rule map: it is only needed transiently while building
    // section caches, and createSectionFile reloads it from cache on demand. Holding it
    // resident pins tens of KB for the whole reading session (more on warm resume into
    // an already-cached chapter, where createSectionFile never runs to clear it).
    cssParser->clear();
    LOG_DBG("EBP", "Loaded ePub: %s", filepath.c_str());
    return true;
  }

  // If we didn't load from cache above and we aren't allowed to build, fail now
  if (!buildIfMissing) {
    return false;
  }

  // Cache doesn't exist or is invalid, build it
  LOG_DBG("EBP", "Cache not found, building spine/TOC cache");
  setupCacheDir();

  const uint32_t indexingStart = bobo::time::millis();

  // Begin building cache - stream entries to disk immediately
  if (!bookMetadataCache->beginWrite()) {
    LOG_ERR("EBP", "Could not begin writing cache");
    return false;
  }

  // OPF Pass
  const uint32_t opfStart = bobo::time::millis();
  BookMetadataCache::BookMetadata bookMetadata;
  if (!bookMetadataCache->beginContentOpfPass()) {
    LOG_ERR("EBP", "Could not begin writing content.opf pass");
    return false;
  }
  if (!parseContentOpf(bookMetadata)) {
    LOG_ERR("EBP", "Could not parse content.opf");
    return false;
  }
  discoverCssFilesFromZip();
  if (!bookMetadataCache->endContentOpfPass()) {
    LOG_ERR("EBP", "Could not end writing content.opf pass");
    return false;
  }
  LOG_DBG("EBP", "OPF pass completed in %lu ms", bobo::time::millis() - opfStart);

  // TOC Pass - try EPUB 3 nav first, fall back to NCX
  const uint32_t tocStart = bobo::time::millis();
  if (!bookMetadataCache->beginTocPass()) {
    LOG_ERR("EBP", "Could not begin writing toc pass");
    return false;
  }

  bool tocParsed = false;

  // Try EPUB 3 nav document first (preferred). One that parses but yields no entry (its toc nav not
  // found, say) counts as failed: the NCX may still have them.
  if (!tocNavItem.empty()) {
    LOG_DBG("EBP", "Attempting to parse EPUB 3 nav document");
    const int entriesBefore = bookMetadataCache->getTocCount();
    tocParsed = parseTocNavFile() && bookMetadataCache->getTocCount() > entriesBefore;
  }

  // Fall back to NCX if nav parsing failed or wasn't available
  if (!tocParsed && !tocNcxItem.empty()) {
    LOG_DBG("EBP", "Falling back to NCX TOC");
    tocParsed = parseTocNcxFile();
  }

  if (!tocParsed) {
    LOG_ERR("EBP", "Warning: Could not parse any TOC format");
    // Continue anyway - book will work without TOC
  }

  if (!bookMetadataCache->endTocPass()) {
    LOG_ERR("EBP", "Could not end writing toc pass");
    return false;
  }
  LOG_DBG("EBP", "TOC pass completed in %lu ms", bobo::time::millis() - tocStart);

  // Close the cache files
  if (!bookMetadataCache->endWrite()) {
    LOG_ERR("EBP", "Could not end writing cache");
    return false;
  }

  // Build final book.bin
  const uint32_t buildStart = bobo::time::millis();
  if (!bookMetadataCache->buildBookBin(filepath, bookMetadata)) {
    LOG_ERR("EBP", "Could not update mappings and sizes");
    return false;
  }
  LOG_DBG("EBP", "buildBookBin completed in %lu ms", bobo::time::millis() - buildStart);
  LOG_DBG("EBP", "Total indexing completed in %lu ms", bobo::time::millis() - indexingStart);

  if (!bookMetadataCache->cleanupTmpFiles()) {
    LOG_DBG("EBP", "Could not cleanup tmp files - ignoring");
  }

  if (!skipLoadingCss) {
    // Parse CSS before reloading book.bin to leave more heap for CSS rule-table growth.
    bookMetadataCache.reset();
    if (parseCssFiles(cssParser->inspectCache()) != CssParser::ParseResult::Error) {
      bobo::storage::removeDir((cachePath + "/sections").c_str());
    }
  }

  // Reload the cache from disk so it's in the correct state
  bookMetadataCache = makeUniqueNoThrow<BookMetadataCache>(cachePath);
  if (!bookMetadataCache || !bookMetadataCache->load()) {
    LOG_ERR("EBP", "Failed to reload cache after writing");
    return false;
  }

  LOG_DBG("EBP", "Loaded ePub: %s", filepath.c_str());
  return true;
}

bool Epub::loadMetadata(std::string& title, std::string& author) {
  title.clear();
  author.clear();

  auto metadataCache = makeUniqueNoThrow<BookMetadataCache>(cachePath);
  if (metadataCache && metadataCache->load()) {
    title = metadataCache->coreMetadata.title;
    author = metadataCache->coreMetadata.author;
    return true;
  }
  if (!metadataCache) {
    LOG_ERR("EBP", "Could not allocate metadata cache reader");
  }
  metadataCache.reset();
  if (plainText) {
    txt::titleFromFileName(filepath, title, author);
    return true;
  }

  ZipFile zip(filepath);
  if (!zip.open()) {
    LOG_DBG("EBP", "Could not open ePub for package metadata: %s", filepath.c_str());
    return false;
  }

  BookMetadataCache::BookMetadata metadata;
  const bool loaded = parseContentOpf(metadata, /*writeSpineEntries=*/false, /*metadataOnly=*/true, &zip);
  zip.close();
  if (!loaded) return false;

  title = std::move(metadata.title);
  author = std::move(metadata.author);
  return true;
}

bool Epub::clearCache() const {
  if (!bobo::storage::exists(cachePath.c_str())) {
    LOG_DBG("EPB", "Cache does not exist, no action needed");
    return true;
  }

  if (!bobo::storage::removeDir(cachePath.c_str())) {
    LOG_ERR("EPB", "Failed to clear cache");
    return false;
  }

  LOG_DBG("EPB", "Cache cleared successfully");
  return true;
}

void Epub::setupCacheDir() const {
  if (bobo::storage::exists(cachePath.c_str())) {
    return;
  }

  bobo::storage::mkdir(cachePath.c_str());
}

const std::string& Epub::getCachePath() const { return cachePath; }

const std::string& Epub::getPath() const { return filepath; }

const std::string& Epub::getTitle() const {
  static std::string blank;
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) return blank;
  return bookMetadataCache->coreMetadata.title;
}

const std::string& Epub::getAuthor() const {
  static std::string blank;
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) return blank;
  return bookMetadataCache->coreMetadata.author;
}

const std::string& Epub::getLanguage() const {
  static std::string blank;
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) return blank;
  return bookMetadataCache->coreMetadata.language;
}

uint8_t* Epub::readItemContentsToBytes(const std::string& itemHref, size_t* size, const bool trailingNullByte) const {
  if (itemHref.empty()) {
    LOG_DBG("EBP", "Failed to read item, empty href");
    return nullptr;
  }
  if (plainText) {
    LOG_DBG("EBP", "Plain-text book has no item %s", itemHref.c_str());
    return nullptr;
  }

  const std::string path = FsHelpers::normalisePath(itemHref);
  const auto source = nativeItemPath(path);
  if (!source.empty()) {
    WeReadPrivateCache::Reader file;
    if (!file.open(source)) return nullptr;
    const size_t bytes = file.size();
    if (bytes > SIZE_MAX - (trailingNullByte ? 1 : 0)) return nullptr;
    // The public byte-reader API transfers malloc ownership to its caller.
    auto* data = static_cast<uint8_t*>(malloc(std::max(size_t(1), bytes + (trailingNullByte ? 1 : 0))));
    if (!data) return nullptr;
    if (file.read(data, bytes) != bytes) {
      free(data);
      return nullptr;
    }
    if (trailingNullByte) data[bytes] = 0;
    if (size) *size = bytes;
    return data;
  }

  const auto content = ZipFile(filepath).readFileToMemory(path.c_str(), size, trailingNullByte);
  if (!content) {
    LOG_DBG("EBP", "Failed to read item %s", path.c_str());
    return nullptr;
  }

  return content;
}

bool Epub::readItemContentsToStream(const std::string& itemHref, Print& out, const size_t chunkSize,
                                    const bool allowEarlyStop) const {
  if (itemHref.empty()) {
    LOG_DBG("EBP", "Failed to read item, empty href");
    return false;
  }
  if (plainText) {
    uint32_t chapter = 0;
    return txt::parseChapterHref(FsHelpers::normalisePath(itemHref), chapter) &&
           txt::streamChapterHtml(filepath, cachePath, chapter, out);
  }

  const std::string path = FsHelpers::normalisePath(itemHref);
  const auto source = nativeItemPath(path);
  if (!source.empty()) {
    WeReadPrivateCache::Reader file;
    if (!file.open(source)) return false;
    auto buffer = makeUniqueNoThrow<uint8_t[]>(1024);
    if (!buffer) return false;
    while (file.available()) {
      const int got = file.read(buffer.get(), 1024);
      if (got <= 0) return false;
      if (out.write(buffer.get(), got) != static_cast<size_t>(got)) return allowEarlyStop;
    }
    return true;
  }

  return ZipFile(filepath).readFileToStream(path.c_str(), out, chunkSize, allowEarlyStop);
}

bool Epub::extractItemToFile(const std::string& itemHref, const std::string& destPath) const {
  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("EBP", destPath, out)) {
    return false;
  }
  // Large images dominate lazy extraction. Match the section streamer size to
  // halve SD read/write calls while adding only 8 KB of transient ZIP buffers.
  const bool ok = readItemContentsToStream(itemHref, out, 8192);
  out.flush();
  out.close();
  if (!ok) {
    bobo::storage::remove(destPath.c_str());
  }
  return ok;
}

bool Epub::getItemSize(const std::string& itemHref, size_t* size) const {
  const std::string path = FsHelpers::normalisePath(itemHref);
  if (plainText) {
    uint32_t chapter = 0;
    size_t bytes = 0;
    if (!txt::parseChapterHref(path, chapter) || !txt::chapterSize(cachePath, chapter, bytes)) return false;
    if (size) *size = bytes;
    return true;
  }
  const auto source = nativeItemPath(path);
  if (!source.empty()) {
    WeReadPrivateCache::Reader file;
    if (!file.open(source)) return false;
    if (size) *size = file.size();
    return true;
  }

  return ZipFile(filepath).getInflatedFileSize(path.c_str(), size);
}

int Epub::getSpineItemsCount() const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    return 0;
  }
  return bookMetadataCache->getSpineCount();
}

size_t Epub::getCumulativeSpineItemSize(const int spineIndex) const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    return 0;
  }
  return bookMetadataCache->getCumulativeSize(spineIndex);
}

BookMetadataCache::SpineEntry Epub::getSpineItem(const int spineIndex) const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    LOG_ERR("EBP", "getSpineItem called but cache not loaded");
    return {};
  }

  if (spineIndex < 0 || spineIndex >= bookMetadataCache->getSpineCount()) {
    LOG_ERR("EBP", "getSpineItem index:%d is out of range", spineIndex);
    return bookMetadataCache->getSpineEntry(0);
  }

  return bookMetadataCache->getSpineEntry(spineIndex);
}

BookMetadataCache::TocEntry Epub::getTocItem(const int tocIndex) const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    LOG_DBG("EBP", "getTocItem called but cache not loaded");
    return {};
  }

  if (tocIndex < 0 || tocIndex >= bookMetadataCache->getTocCount()) {
    LOG_DBG("EBP", "getTocItem index:%d is out of range", tocIndex);
    return {};
  }

  return bookMetadataCache->getTocEntry(tocIndex);
}

int Epub::getTocItemsCount() const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    return 0;
  }

  return bookMetadataCache->getTocCount();
}

// work out the section index for a toc index
int Epub::getSpineIndexForTocIndex(const int tocIndex) const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    LOG_ERR("EBP", "getSpineIndexForTocIndex called but cache not loaded");
    return 0;
  }

  if (tocIndex < 0 || tocIndex >= bookMetadataCache->getTocCount()) {
    LOG_ERR("EBP", "getSpineIndexForTocIndex: tocIndex %d out of range", tocIndex);
    return 0;
  }

  const int spineIndex = bookMetadataCache->getTocEntry(tocIndex).spineIndex;
  if (spineIndex < 0) {
    LOG_DBG("EBP", "Section not found for TOC index %d", tocIndex);
    return 0;
  }

  return spineIndex;
}

int Epub::getTocIndexForSpineIndex(const int spineIndex) const { return getSpineItem(spineIndex).tocIndex; }

size_t Epub::getBookSize() const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded() || bookMetadataCache->getSpineCount() == 0) {
    return 0;
  }
  return getCumulativeSpineItemSize(getSpineItemsCount() - 1);
}

int Epub::getSpineIndexForTextReference() const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    LOG_ERR("EBP", "getSpineIndexForTextReference called but cache not loaded");
    return 0;
  }
  LOG_DBG("EBP", "Core Metadata: cover(%d)=%s, textReference(%d)=%s",
          bookMetadataCache->coreMetadata.coverItemHref.size(), bookMetadataCache->coreMetadata.coverItemHref.c_str(),
          bookMetadataCache->coreMetadata.textReferenceHref.size(),
          bookMetadataCache->coreMetadata.textReferenceHref.c_str());

  if (bookMetadataCache->coreMetadata.textReferenceHref.empty()) {
    // there was no textReference in epub, so we return 0 (the first chapter)
    return 0;
  }

  // loop through spine items to get the correct index matching the text href
  for (size_t i = 0; i < getSpineItemsCount(); i++) {
    if (getSpineItem(i).href == bookMetadataCache->coreMetadata.textReferenceHref) {
      LOG_DBG("EBP", "Text reference %s found at index %d", bookMetadataCache->coreMetadata.textReferenceHref.c_str(),
              i);
      return i;
    }
  }
  // This should not happen, as we checked for empty textReferenceHref earlier
  LOG_DBG("EBP", "Section not found for text reference");
  return 0;
}

// Calculate progress in book (returns 0.0-1.0)
float Epub::calculateProgress(const int currentSpineIndex, const float currentSpineRead) const {
  const size_t bookSize = getBookSize();
  if (bookSize == 0) {
    return 0.0f;
  }
  const size_t prevChapterSize = (currentSpineIndex >= 1) ? getCumulativeSpineItemSize(currentSpineIndex - 1) : 0;
  const size_t curChapterSize = getCumulativeSpineItemSize(currentSpineIndex) - prevChapterSize;
  const float sectionProgSize = currentSpineRead * static_cast<float>(curChapterSize);
  const float totalProgress = static_cast<float>(prevChapterSize) + sectionProgSize;
  return totalProgress / static_cast<float>(bookSize);
}

namespace {
uint32_t hrefHash(const std::string& s) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (const char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 16777619u;
  }
  return h;
}
}  // namespace

int Epub::resolveHrefToSpineIndex(const std::string& href) const {
  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) return -1;

  // Split before decoding so escaped '#' characters in filenames stay part of the path.
  const size_t hashPos = href.find('#');
  const std::string rawTarget = hashPos != std::string::npos ? href.substr(0, hashPos) : href;
  const std::string target = FsHelpers::normalisePath(FsHelpers::decodeUriEscapes(rawTarget));

  // Same-file reference (anchor-only)
  if (target.empty()) return -1;

  // Extract just the filename for comparison
  size_t targetSlash = target.find_last_of('/');
  std::string targetFilename = (targetSlash != std::string::npos) ? target.substr(targetSlash + 1) : target;

  if (hrefIndex_.empty()) buildHrefIndex();
  const auto fileName = [](const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
  };
  // Candidates by hash, lowest spine index first; each confirmed against its record.
  const auto lookup = [this](const std::vector<std::pair<uint32_t, int16_t>>& index, const std::string& key,
                             const auto& matches) {
    const uint32_t h = hrefHash(key);
    for (auto it = std::lower_bound(index.begin(), index.end(), std::make_pair(h, int16_t{-1}));
         it != index.end() && it->first == h; ++it) {
      if (matches(getSpineItem(it->second).href)) return static_cast<int>(it->second);
    }
    return -1;
  };
  // upstream 3c42dfde (#4472): an exact path match anywhere beats the first filename-only match.
  const int exact = lookup(hrefIndex_, target, [&](const std::string& href) { return href == target; });
  if (exact >= 0) return exact;
  return lookup(nameIndex_, targetFilename, [&](const std::string& href) { return fileName(href) == targetFilename; });
}

void Epub::buildHrefIndex() const {
  const int count = getSpineItemsCount();
  hrefIndex_.reserve(count);
  nameIndex_.reserve(count);
  for (int i = 0; i < count; i++) {
    const std::string href = getSpineItem(i).href;
    const size_t slash = href.find_last_of('/');
    hrefIndex_.emplace_back(hrefHash(href), static_cast<int16_t>(i));
    nameIndex_.emplace_back(hrefHash(slash == std::string::npos ? href : href.substr(slash + 1)), static_cast<int16_t>(i));
  }
  std::sort(hrefIndex_.begin(), hrefIndex_.end());
  std::sort(nameIndex_.begin(), nameIndex_.end());
}

bool Epub::readDescription(std::string& out) {
  out.clear();
  if (plainText) return true;
  // Parser input and metadata outlive parsing but exceed the small task stack budget.
  auto metadata = makeUniqueNoThrow<BookMetadataCache::BookMetadata>();
  auto zip = makeUniqueNoThrow<ZipFile>(filepath);
  if (!metadata || !zip || !zip->open()) return false;
  const bool loaded = parseContentOpf(*metadata, /*writeSpineEntries=*/false, /*metadataOnly=*/true, zip.get());
  zip.reset();
  if (!loaded) return false;
  // Descriptions are often HTML: keep the text, one space for any run of whitespace or a tag.
  const std::string& in = metadata->description;
  out.reserve(in.size());
  bool space = false;
  const auto put = [&](const char* s) {
    if (space && !out.empty()) out.push_back(' ');
    space = false;
    out.append(s);
  };
  for (size_t i = 0; i < in.size(); ++i) {
    const char c = in[i];
    if (c == '<') {
      const size_t end = in.find('>', i);
      if (end == std::string::npos) break;
      i = end;
      space = true;
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      space = true;
      continue;
    }
    if (c == '&') {
      static constexpr struct {
        const char* name;
        const char* text;
      } kEntities[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&#39;", "'"},
                       {"&apos;", "'"}, {"&nbsp;", " "}};
      bool matched = false;
      for (const auto& e : kEntities) {
        const size_t n = strlen(e.name);
        if (in.compare(i, n, e.name) == 0) {
          put(e.text);
          i += n - 1;
          matched = true;
          break;
        }
      }
      if (matched) continue;
    }
    const char one[2] = {c, '\0'};
    put(one);
  }
  return true;
}
