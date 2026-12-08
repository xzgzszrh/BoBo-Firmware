// Plain-text books (.txt / .md): the lib/Txt chapter index stands in for the
// OPF/NCX pass, and every spine item is a virtual chapter that
// readItemContentsToStream converts to XHTML from its byte range of the source.
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <TxtBook.h>

#include <string>

#include "Epub.h"
#include <bobo/time.h>
bool Epub::loadPlainText(const bool buildIfMissing, const bool skipLoadingCss) {
  const bool indexCurrent = txt::isIndexCurrent(filepath, cachePath);
  if (!indexCurrent || !bookMetadataCache->load()) {
    if (!buildIfMissing) return false;
    const uint32_t started = bobo::time::millis();
    setupCacheDir();
    if (!indexCurrent) {
      // New chapter boundaries invalidate everything derived from the old index. book.bin
      // goes first so an interrupted rebuild can never pair it with a newer index.
      bobo::storage::remove((cachePath + "/book.bin").c_str());
      bobo::storage::removeDir((cachePath + "/html").c_str());
      bobo::storage::removeDir((cachePath + "/sections").c_str());
      if (!txt::buildIndex(filepath, cachePath)) return false;
    }
    bookMetadataCache = makeUniqueNoThrow<BookMetadataCache>(cachePath);
    if (!bookMetadataCache || !buildPlainTextMetadata()) {
      LOG_ERR("EBP", "Could not build metadata for %s", filepath.c_str());
      return false;
    }
    bookMetadataCache = makeUniqueNoThrow<BookMetadataCache>(cachePath);
    if (!bookMetadataCache || !bookMetadataCache->load()) {
      LOG_ERR("EBP", "Failed to reload plain-text metadata");
      return false;
    }
    LOG_DBG("EBP", "Plain-text book prepared in %lu ms", bobo::time::millis() - started);
  }
  // Sections laid out with embedded style expect a CSS cache; plain text has no rules,
  // so an empty complete cache keeps those sections from rebuilding on every open.
  if (!skipLoadingCss && cssParser->inspectCache() != CssParser::CacheStatus::Complete) {
    cssParser->clear();
    if (!cssParser->saveToCache(true)) LOG_ERR("EBP", "Could not write empty CSS cache");
  }
  LOG_DBG("EBP", "Loaded plain-text book: %s", filepath.c_str());
  return true;
}

bool Epub::buildPlainTextMetadata() {
  BookMetadataCache::BookMetadata metadata;
  txt::titleFromFileName(filepath, metadata.title, metadata.author);
  txt::IndexInfo info;
  metadata.language = txt::readIndexInfo(cachePath, info) && info.mostlyCjk ? "zh" : "en";
  metadata.coverItemHref = txt::findCompanionCover(filepath);

  BookMetadataCache& cache = *bookMetadataCache;
  const auto fail = [&cache]() {
    cache.cleanupTmpFiles();
    return false;
  };
  if (!cache.beginWrite() || !cache.beginContentOpfPass()) return fail();
  const bool spineOk =
      txt::forEachChapter(cachePath, &cache, [](void* ctx, const uint32_t index, const uint32_t bytes) {
        static_cast<BookMetadataCache*>(ctx)->createSpineEntryWithSize(txt::chapterHref(index), bytes);
      });
  if (!cache.endContentOpfPass() || !spineOk || !cache.beginTocPass()) return fail();
  const bool tocOk =
      txt::forEachTocEntry(cachePath, metadata.title, &cache,
                           [](void* ctx, const uint32_t spine, const uint8_t level, const std::string& title) {
                             static_cast<BookMetadataCache*>(ctx)->createTocEntryForSpine(
                                 title, txt::chapterHref(spine), level, static_cast<int16_t>(spine));
                           });
  if (!cache.endTocPass() || !tocOk || !cache.endWrite()) return fail();
  const bool built = cache.buildBookBin(filepath, metadata);
  cache.cleanupTmpFiles();
  return built;
}
