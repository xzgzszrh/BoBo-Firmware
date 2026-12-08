#include "EpubReaderActivity.h"
#include "apps/WeReadInstall.h"
#include "reading/WeReadBookPath.h"

#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <WeReadStore.h>

#include <algorithm>
#include <cstdio>
#include <limits>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "EpubReaderUtils.h"
#include "ReaderPerf.h"
#include "ReaderUtils.h"
#include "WeReadStreamer.h"
#include "components/UITheme.h"
#include <bobo/time.h>
EpubReaderActivity::~EpubReaderActivity() {
  highlights_.cancel();
  ImageBlock::setExtractor(nullptr, nullptr);
  // ActivityManager destroys activities with its RenderLock already held;
  // the framebuffer and overlay state are already protected here.
  settleOverlayRefresh();
  discardOverlayPage();  // free the overlay's page snapshot if one is held
  flushProgress(true);

  if (footnoteDepth > 0 && epub) saveLinkStack();
  // Left with the 字体 sheet open: keep what was set there.
  if (storeTextDraft()) SETTINGS.saveToFile();

  resetSection();
  if (progressSync_) progressSync_->closed();
  WeReadStreamer::stop();
  epub.reset();
}

bool EpubReaderActivity::loadBook() {
  auto loadedEpub = makeUniqueNoThrow<Epub>(bookPath, sdpaths::kDataDir);
  if (!loadedEpub) {
    LOG_ERR("ERS", "Failed to allocate EPUB object");
    return false;
  }

  const bool uncached = !bobo::storage::exists((loadedEpub->getCachePath() + "/book.bin").c_str());
  if (uncached) {
    disableFastInitialRefresh();
    GUI.drawPopup(renderer, tr(STR_INDEXING));
  }

  bool loaded;
  const uint32_t loadAt = bobo::time::millis();
  {
    std::optional<GfxRenderer::FrameBufferLoan> loan;
    if (uncached) loan.emplace(renderer);
    loaded = loadedEpub->load(true, SETTINGS.embeddedStyle == 0);
  }
  const uint32_t metaAt = bobo::time::millis();
  LOG_INF("PERF", "open epub.load=%lums cached=%d", static_cast<unsigned long>(metaAt - loadAt), uncached ? 0 : 1);
  if (!loaded) {
    LOG_ERR("ERS", "Failed to load EPUB");
    return false;
  }
  epub = std::move(loadedEpub);

  ImageBlock::clearRenderFailures();
  ImageBlock::setExtractor(epub.get(), [](void* ctx, const char* src, const char* dest) {
    return static_cast<Epub*>(ctx)->extractItemToFile(src, dest);
  });

  epub->setupCacheDir();

  bool hasLocalProgress = false;
  bobo::storage::File f;
  ProgressFile::recover(epub->getCachePath());
  if (bobo::storage::openFileForRead("ERS", epub->getCachePath() + "/progress.bin", f)) {
    uint8_t data[10];
    int dataSize = f.read(data, sizeof(data));
    if (dataSize == 4 || dataSize == 6 || dataSize == 10) {
      hasLocalProgress = true;
      currentSpineIndex = data[0] + (data[1] << 8);
      nextPageNumber = data[2] + (data[3] << 8);
      if (nextPageNumber == UINT16_MAX) {
        LOG_DBG("ERS", "Ignoring stale last-page sentinel from progress cache");
        nextPageNumber = 0;
      }
      cachedSpineIndex = currentSpineIndex;
      LOG_DBG("ERS", "Loaded cache: %d, %d", currentSpineIndex, nextPageNumber);
    }
    if (dataSize == 6 || dataSize == 10) {
      cachedChapterTotalPageCount = data[4] + (data[5] << 8);
    }
    if (dataSize == 10) {
      cachedVisibleTextOffset = static_cast<uint32_t>(data[6]) | (static_cast<uint32_t>(data[7]) << 8) |
                                (static_cast<uint32_t>(data[8]) << 16) | (static_cast<uint32_t>(data[9]) << 24);
    }
  }

  const uint32_t progressAt = bobo::time::millis();
  char streamBookId[64] = {};
  const bool wereadBook = !borrowed() && weread::installed() &&
                          reading::isWeReadBookPath(bookPath) && WeReadStore::findBookIdForPath(bookPath, streamBookId, sizeof(streamBookId));
  const uint32_t idAt = bobo::time::millis();

  // A progress source may start the book where it was last read elsewhere.
  bool sourceStart = false;
  if (!borrowed()) progressSync_ = reading::ProgressSync::forBook(bookPath);
  if (progressSync_) {
    reading::ReaderTarget start;
    progressSync_->opened(*epub, currentSpineIndex, cachedVisibleTextOffset, hasLocalProgress, start);
    if (start.spine >= 0 && start.spine < epub->getSpineItemsCount()) {
      applyProgressTarget(start);
      cloudJumpAt_ = bobo::time::millis();
      cloudBannerPending_ = true;
      sourceStart = true;
    }
  }

  if (!hasLocalProgress && !sourceStart && currentSpineIndex == 0) {
    // No exact cloud position: the cloud's whole-book fraction, if any.
    float initialFraction = 0.0f;
    if (wereadBook && WeReadStore::loadInitialProgress(streamBookId, initialFraction) && initialFraction > 0.01f) {
      jumpToPercent(static_cast<int>(initialFraction * 100.0f + 0.5f));
    }
    if (currentSpineIndex == 0) {
      int textSpineIndex = epub->getSpineIndexForTextReference();
      if (textSpineIndex != 0) {
        currentSpineIndex = textSpineIndex;
        cachedVisibleTextOffset.reset();
        LOG_DBG("ERS", "Opened for first time, navigating to text reference at index %d", textSpineIndex);
      }
    }
  }

  const uint32_t syncAt = bobo::time::millis();
  loadLinkStack();
  loadCachedBookmarks();
  const uint32_t marksAt = bobo::time::millis();

  if (wereadBook) {
    highlights_.setBook(streamBookId);
    if (initialHighlight_) {
      applyHighlightLocation(*initialHighlight_);
      initialHighlight_.reset();
    }
    highlights_.update(*epub, currentSpineIndex, false);
    // A shelf book read online also caches whole in the background: once
    // complete it reads with no network at all. 缓存 in the toolbar turns that
    // off for the book.
    if (epub->usesNativeChapters() && SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE &&
        !WeReadStore::isBookComplete(streamBookId) && !WeReadStreamer::wholeBookDeclined(streamBookId) &&
        WeReadStore::isBookOnShelf(streamBookId))
      WeReadStreamer::requestWholeBook(streamBookId);
    if (epub->usesNativeChapters() && (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE ||
                                       WeReadStreamer::temporaryDownload(streamBookId)))
      WeReadStreamer::start(streamBookId, currentSpineIndex, epub->getSpineItemsCount(),
                            WeReadStreamer::temporaryDownload(streamBookId));
  }

  LOG_INF("PERF", "open meta: progress=%lums id=%lums sync=%lums marks=%lums weread=%lums",
          static_cast<unsigned long>(progressAt - metaAt), static_cast<unsigned long>(idAt - progressAt),
          static_cast<unsigned long>(syncAt - idAt), static_cast<unsigned long>(marksAt - syncAt),
          static_cast<unsigned long>(bobo::time::millis() - marksAt));
  return true;
}

ChapterPosition EpubReaderActivity::chapterPosition() const {
  if (section) return {section->currentPage, section->estimatedTotalPages()};
  return {nextPageNumber, cachedChapterTotalPageCount};
}

int EpubReaderActivity::bookPercentFor(const ChapterPosition& position) const {
  if (!epub || epub->getBookSize() == 0 || !position.hasTotal()) return 0;
  // The page index can run past the chapter's estimated total while it is still
  // building, so the fraction is clamped before the cast.
  const float fraction = epub->calculateProgress(currentSpineIndex, position.chapterFraction());
  return static_cast<int>(std::clamp(fraction, 0.0f, 1.0f) * 100.0f + 0.5f);
}

bool EpubReaderActivity::isAtEndOfBook() const { return epub && currentSpineIndex >= epub->getSpineItemsCount(); }

void EpubReaderActivity::onReturnFromEndOfBook() {
  if (epub && epub->getSpineItemsCount() > 0) {
    currentSpineIndex = epub->getSpineItemsCount() - 1;
    nextPageNumber = 0;
    pendingPageJump = std::numeric_limits<uint16_t>::max();
  }
}

void EpubReaderActivity::applyInitialOrientation() {
  ReaderActivity::applyInitialOrientation();
  appliedOrientation = SETTINGS.orientation;
}

void EpubReaderActivity::applyOrientation(const uint8_t orientation) {
  // Also runs when SETTINGS already holds the new value but this layout was
  // built for the old one — that is what an external change looks like here.
  if (SETTINGS.orientation == orientation && appliedOrientation == orientation) {
    return;
  }

  RenderLock lock(*this);
  keepReadingPosition();

  if (SETTINGS.orientation != orientation) {
    SETTINGS.orientation = orientation;
    SETTINGS.saveToFile();
  }
  ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
  appliedOrientation = orientation;
  resetSection();
}

bool EpubReaderActivity::applyDeferredReposition() {
  if ((!cachedVisibleTextOffset.has_value() && cachedChapterTotalPageCount == 0) || !section || section->isBuilding()) {
    return false;
  }
  bool changed = false;
  if (currentSpineIndex == cachedSpineIndex) {
    int newPage = section->currentPage;
    bool mappedOffset = false;
    if (cachedVisibleTextOffset.has_value()) {
      if (const auto offsetPage = section->getPageForVisibleTextOffset(*cachedVisibleTextOffset)) {
        newPage = *offsetPage;
        mappedOffset = true;
      }
    }
    if (!mappedOffset && cachedChapterTotalPageCount > 0 && section->pageCount != cachedChapterTotalPageCount) {
      const float progress = static_cast<float>(section->currentPage) / static_cast<float>(cachedChapterTotalPageCount);
      newPage = static_cast<int>(progress * static_cast<float>(section->pageCount));
    }
    if (newPage < 0) newPage = 0;
    if (section->pageCount > 0 && newPage >= static_cast<int>(section->pageCount)) {
      newPage = section->pageCount - 1;
    }
    if (newPage != section->currentPage) {
      section->currentPage = newPage;
      changed = true;
    }
  }
  clearDeferredReposition();
  return changed;
}

void EpubReaderActivity::clearDeferredReposition() {
  cachedChapterTotalPageCount = 0;
  cachedVisibleTextOffset.reset();
}

bool EpubReaderActivity::saveProgress(int spineIndex, int currentPage, int pageCount) {
  PendingProgress progress;
  progress.spine = spineIndex;
  progress.page = currentPage;
  progress.pageCount = pageCount;
  if (section && spineIndex == currentSpineIndex && currentPage >= 0 && currentPage < section->pageCount) {
    progress.offset = (currentPage == section->currentPage && currentPageVisibleOffset.has_value())
                          ? currentPageVisibleOffset
                          : section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage));
  }
  progressPending_ = false;  // this write supersedes a queued one
  const bool ok = writeProgress(progress);
  if (ok) writtenProgressSpine_ = spineIndex;
  return ok;
}

void EpubReaderActivity::queueProgress(const int spineIndex, const int currentPage, const int pageCount) {
  PendingProgress progress;
  progress.spine = spineIndex;
  progress.page = currentPage;
  progress.pageCount = pageCount;
  if (section && spineIndex == currentSpineIndex && currentPage >= 0 && currentPage < section->pageCount) {
    progress.offset = (currentPage == section->currentPage && currentPageVisibleOffset.has_value())
                          ? currentPageVisibleOffset
                          : section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage));
  }
  progress.queuedAt = bobo::time::millis();
  pendingProgress_ = progress;
  progressPending_ = true;
}

void EpubReaderActivity::flushProgress(const bool force) {
  if (!progressPending_.load() || !epub) return;
  PendingProgress progress;
  {
    RenderLock lock(force ? RenderLock::Mode::Blocking : RenderLock::Mode::Try);
    if (!lock.ownsLock() || !progressPending_.load()) return;
    const bool settled = bobo::time::millis() - pendingProgress_.queuedAt >= PROGRESS_SETTLE_MS;
    if (!force && !settled && pendingProgress_.spine == writtenProgressSpine_) return;
    progress = pendingProgress_;
    progressPending_ = false;
  }
  if (writeProgress(progress)) {
    writtenProgressSpine_ = progress.spine;
    return;
  }
  // Retried once it settles again, unless a newer page was queued meanwhile.
  RenderLock lock(RenderLock::Mode::Try);
  if (!force && lock.ownsLock() && !progressPending_.load()) {
    pendingProgress_ = progress;
    pendingProgress_.queuedAt = bobo::time::millis();
    progressPending_ = true;
  }
}

// Main task, outside the render lock: touches only the epub's RAM tables and the card.
bool EpubReaderActivity::writeProgress(const PendingProgress& progress) {
  const bool ok =
      EpubReaderUtils::saveProgress(*epub, progress.spine, progress.page, progress.pageCount, progress.offset);
  if (ok && progressSync_) {
    const float frac = (progress.pageCount > 0)
                           ? (static_cast<float>(progress.page) / static_cast<float>(progress.pageCount))
                           : 0.0f;
    progressSync_->pageShown(*epub, progress.spine, progress.offset.value_or(0),
                             epub->calculateProgress(progress.spine, frac));
  }
  const auto& bookId = highlights_.bookId();
  if (ok && !bookId.empty() &&
      (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE ||
       WeReadStreamer::temporaryDownload(bookId.c_str())))
    WeReadStreamer::notifyUserChapter(progress.spine);
  return ok;
}

// A layout thrown away on an error (or released for a relayout / child
// screen) is rebuilt from scratch; land back on the text being read, not on
// the page the chapter was entered at.
void EpubReaderActivity::keepReadingPosition() {
  if (!section) return;
  rememberCurrentContentOffset();
  cachedSpineIndex = currentSpineIndex;
  cachedChapterTotalPageCount = section->pageCount;
  nextPageNumber = section->currentPage;
}

void EpubReaderActivity::resetSection() {
  section.reset();
  prefetchedPage_.reset();
  prefetchedSection_ = nullptr;
  // Turning into the chapter the idle builder is laying out keeps that build: openSection() takes it
  // over instead of suspending it and laying the chapter out again from its first byte.
  if (aheadSpine_ != currentSpineIndex) {
    aheadSection_.reset();
    aheadSpine_ = -1;
  }
  nextReadySpine_ = prevReadySpine_ = -1;
  chapterToc_.clear();
}

void EpubReaderActivity::rememberCurrentContentOffset() {
  cachedVisibleTextOffset.reset();
  if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
    cachedVisibleTextOffset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(section->currentPage));
  }
}

std::string EpubReaderActivity::getBookThumbBmpPath() const {
  if (!highlights_.bookId().empty()) {
    const auto cover = WeReadStore::coverPath(WeReadStore::bookDirectory(highlights_.bookId().c_str()));
    if (bobo::storage::exists(cover.c_str())) return cover;
  }
  return epub ? epub->getThumbBmpPath() : "";
}

ScreenshotInfo EpubReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  info.readerType = ScreenshotInfo::ReaderType::Epub;
  if (epub) {
    snprintf(info.title, sizeof(info.title), "%s", epub->getTitle().c_str());
    info.spineIndex = currentSpineIndex;
  }
  if (section) {
    info.currentPage = section->currentPage + 1;
    info.totalPages = section->estimatedTotalPages();
    // A live section always belongs to the open epub.
    if (epub->getBookSize() > 0 && info.totalPages > 0) {
      const float chapterProgress = static_cast<float>(section->currentPage) / static_cast<float>(info.totalPages);
      const int pct = static_cast<int>(epub->calculateProgress(currentSpineIndex, chapterProgress) * 100.0f + 0.5f);
      info.progressPercent = std::clamp(pct, 0, 100);
    }
  }
  return info;
}
