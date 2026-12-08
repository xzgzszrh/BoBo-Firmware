#include <FontCacheManager.h>
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/input.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_system.h>
#include <algorithm>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "ReaderPerf.h"
#include "WeReadStreamer.h"
#include "activities/weread/WeReadBackground.h"
#include "components/ButtonDevice.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "util/ScreenshotUtil.h"
#include <bobo/sys.h>
namespace {
// Baseline of the one-line notices drawn in place of an unreadable page.
constexpr int kPageMessageY = ui::pick(300, 376);
}  // namespace

void EpubReaderActivity::renderBook() {
  const uint32_t renderAt = bobo::time::millis();
  const uint32_t rasterAt = readerperf::rasterCount();
  showSlowTurnHint_ = slowTurnHintRequested_.exchange(false);
  fastTurnFrame_ = fastTurnRequested_.exchange(false);
  const bool aaCatchUpAsked = aaCatchUpRequested_.exchange(false, std::memory_order_acquire);
  const int aaPrevSpine = aaShownSpine_, aaPrevPage = aaShownPage_;
  aaShownSpine_ = aaShownPage_ = -1;  // until renderContents() shows a page
  aaCatchUpFrame_ = false;
  aaPageOwed_ = false;
  // loop() learns what this render left on screen, on every way out of it.
  struct AaShownReport {
    EpubReaderActivity& reader;
    ~AaShownReport() {
      reader.aaShownAt_.store(bobo::time::millis(), std::memory_order_relaxed);
      reader.aaShown_.store(reader.aaPageOwed_ ? EpubReaderActivity::AA_SHOWN_OWED : EpubReaderActivity::AA_SHOWN_DONE,
                            std::memory_order_release);
    }
  } aaShownReport{*this};
  currentPageLinks.clear();
  if (!epub) return;
  // Runs under the render task's RenderLock; catches every requestUpdate()
  // exit from the overlay while its deferred chrome refresh is still pending.
  settleOverlayRefresh();

  const int spineCount = epub->getSpineItemsCount();
  currentSpineIndex = std::clamp(currentSpineIndex, 0, spineCount);
  if (currentSpineIndex == spineCount) {
    return;
  }

  if (epub->usesNativeChapters() && !highlights_.bookId().empty() &&
      !WeReadStreamer::isChapterAvailable(highlights_.bookId().c_str(), currentSpineIndex)) {
    if (missingChapter_.exchange(currentSpineIndex) != currentSpineIndex) missingState_.store(1);
    renderer.clearScreen();
    int y = renderer.getScreenHeight() / 2 - ui::pick(40, 50);
    const int state = missingState_.load();
    const char* message = state == 4   ? tr(STR_WRK_PAID_CHAPTER)
                          : state == 3 ? tr(STR_WR_CHAPTER_RETRY)
                          : state == 2 ? tr(STR_WR_CHAPTER_OFFLINE)
                                       : tr(STR_WR_CHAPTER_LOADING);
    for (const auto& line :
         renderer.wrappedText(UI_10_FONT_ID, message, renderer.getScreenWidth() - ui::pick(64, 80), 3)) {
      renderer.drawCenteredText(UI_10_FONT_ID, y, line.c_str());
      y += renderer.getLineHeight(UI_10_FONT_ID) + ui::pick(6, 8);
    }
    renderer.drawCenteredText(SMALL_FONT_ID, y + ui::pick(100, 126), tr(STR_WR_CHAPTER_BACK));
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);
  orientedMarginTop += SETTINGS.screenMargin;
  orientedMarginLeft += SETTINGS.screenMargin;
  orientedMarginRight += SETTINGS.screenMargin;

  const uint8_t statusBarHeight = UITheme::getInstance().getStatusBarHeight();

  if (automaticPageTurnActive &&
      (statusBarHeight == 0 || statusBarHeight == UITheme::getInstance().getProgressBarHeight())) {
    orientedMarginBottom +=
        std::max(SETTINGS.screenMargin,
                 static_cast<uint8_t>(statusBarHeight + UITheme::getInstance().getMetrics().statusBarVerticalMargin));
  } else {
    orientedMarginBottom += std::max(SETTINGS.screenMargin, statusBarHeight);
  }
  if constexpr (buttonui::kEnabled) {
    // Reserve the light guide strip (书架 / 目录 / 书签 / 设置) at the foot of the page.
    orientedMarginBottom += ui::px(40);
  }

  const uint16_t viewportWidth = renderer.getScreenWidth() - orientedMarginLeft - orientedMarginRight;
  const uint16_t viewportHeight = renderer.getScreenHeight() - orientedMarginTop - orientedMarginBottom;
  buildViewportWidth = viewportWidth;
  buildViewportHeight = viewportHeight;

  const ReaderRenderSpec renderSpec = SETTINGS.readerRenderSpec(viewportWidth, viewportHeight);

  uint32_t sectionMs = 0;
  char sectionKind = '-';
  if (!section) {
    const uint32_t sectionAt = bobo::time::millis();
    perfSectionKind_ = 'c';
    if (!openSection(renderSpec)) return;
    sectionMs = bobo::time::millis() - sectionAt;
    sectionKind = perfSectionKind_;
    const size_t spineBytes = epub->getCumulativeSpineItemSize(currentSpineIndex) -
                              (currentSpineIndex > 0 ? epub->getCumulativeSpineItemSize(currentSpineIndex - 1) : 0);
    LOG_INF("PERF", "section spine=%d kind=%c pages=%d%s bytes=%u ms=%lu", currentSpineIndex, sectionKind,
            section->pageCount, section->isBuilding() ? "+" : "", static_cast<unsigned>(spineBytes),
            static_cast<unsigned long>(sectionMs));
  }
  const uint32_t extendAt = bobo::time::millis();
  if (!buildToCurrentPage(renderSpec)) return;
  sectionMs += bobo::time::millis() - extendAt;

  if (!section->isBuilding() && section->pageCount > 0 &&
      section->currentPage >= static_cast<int>(section->pageCount)) {
    section->currentPage = section->pageCount - 1;
  }

  applyDeferredReposition();

  renderer.clearScreen();

  if (section->pageCount == 0) {
    LOG_DBG("ERS", "No pages to render");
    renderer.drawCenteredText(UI_12_FONT_ID, kPageMessageY, tr(STR_EMPTY_CHAPTER), true, EpdFontFamily::BOLD);
    renderStatusBar();
    renderer.displayBuffer();
    pageBufferStale = false;
    automaticPageTurnActive = false;
    return;
  }

  if (section->currentPage < 0 || section->currentPage >= section->pageCount) {
    LOG_DBG("ERS", "Page out of bounds: %d (max %d)", section->currentPage, section->pageCount);
    renderer.drawCenteredText(UI_12_FONT_ID, kPageMessageY, tr(STR_OUT_OF_BOUNDS), true, EpdFontFamily::BOLD);
    renderStatusBar();
    renderer.displayBuffer();
    automaticPageTurnActive = false;
    return;
  }

  updateBookmarkFlag();

  uint32_t loadMs = 0, postAt = 0, prewarmNextMs = 0;
  bool prefetched = false;
  {
    const uint32_t loadAt = bobo::time::millis();
    prefetched = prefetchedPage_ && prefetchedSection_ == section.get() && prefetchedSpine_ == currentSpineIndex &&
                 prefetchedPageIndex_ == section->currentPage;
    auto p = prefetched ? std::move(prefetchedPage_) : section->loadPage(section->currentPage);
    loadMs = bobo::time::millis() - loadAt;
    if (!p) {
      LOG_ERR("ERS", "Failed to load page from SD - clearing section cache");
      automaticPageTurnActive = false;
      const bool giveUp = ++pageLoadRetryCount > MAX_PAGE_LOAD_RETRIES;
      keepReadingPosition();
      section->abandonBuild();
      section->clearCache();
      resetSection();
      if (giveUp) {
        LOG_ERR("ERS", "Page load retry limit reached, aborting");
        pageLoadRetryCount = 0;
        renderer.clearScreen();
        renderer.drawCenteredText(UI_12_FONT_ID, kPageMessageY, tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
        renderer.displayBuffer();
        return;
      }
      requestUpdate();
      return;
    }
    pageLoadRetryCount = 0;

    currentPageVisibleOffset = p->visibleTextOffset;
    currentPageFootnotes = std::move(p->footnotes);
    currentPageLinks = std::move(p->links);
    currentPageLinkMarginLeft = orientedMarginLeft;
    currentPageLinkMarginTop = orientedMarginTop;

    // The overlay and non-tiled grayscale renderer share the renderer's single
    // stored-BW slot. Release the old page snapshot before renderContents()
    // needs that slot, then snapshot the newly rendered page below.
    discardOverlayPage();

    // The catch-up re-shows the text page it was asked for, on screen already without its grays. Input that
    // overtook it before it started makes it a quick-turn frame (the page still owes its grays).
    if (aaCatchUpAsked && !fastTurnFrame_ && !showSlowTurnHint_ && !forcedRefreshPending &&
        overlay == Overlay::None && currentSpineIndex == aaPrevSpine && section->currentPage == aaPrevPage &&
        !p->hasImages()) {
      aaCatchUpFrame_ = aaInputEpoch_.load(std::memory_order_relaxed) == aaRequestEpoch_;
      fastTurnFrame_ = !aaCatchUpFrame_;
    }
    aaShownSpine_ = currentSpineIndex;
    aaShownPage_ = section->currentPage;
    const auto start = bobo::time::millis();
    renderContents(std::move(p), orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft);
    LOG_DBG("ERS", "Rendered page in %dms", bobo::time::millis() - start);
    lastRenderCompleteMs = bobo::time::millis();
    postAt = lastRenderCompleteMs;
    // The next page's glyphs are warmed once the reader is still (prewarmNextWhenIdle), not here inside the render
    // lock: on SiFli that was 100-350 ms of rasterizing right after each page appeared, and a quick next turn waited
    // for it (11-24, once the SRAM floor below stopped skipping it).
    nextPrewarmPending_ = true;
    prewarmNextMs = bobo::time::millis() - postAt;
    if (!aaCatchUpFrame_) markPageRendered();  // the same page again is no reading activity
  }

  const uint32_t saveAt = bobo::time::millis();
  const int shownPageCount = section->estimatedTotalPages();
  if (currentSpineIndex != lastSavedSpineIndex || section->currentPage != lastSavedPage ||
      shownPageCount != lastSavedPageCount) {
    // Written from loop() (flushProgress), off the render path.
    queueProgress(currentSpineIndex, section->currentPage, shownPageCount);
    lastSavedSpineIndex = currentSpineIndex;
    lastSavedPage = section->currentPage;
    lastSavedPageCount = shownPageCount;
  }

  const uint32_t saveMs = bobo::time::millis() - saveAt;
  if (pendingScreenshot) {
    pendingScreenshot = false;
    ScreenshotUtil::takeScreenshot(renderer);
  }

  if (showBookmarkMessage) {
    GUI.drawPopup(renderer, bookmarkRemoved ? tr(STR_BOOKMARK_REMOVED) : tr(STR_BOOKMARK_ADDED));
  }

  pageBufferStale = false;  // the page is back in the framebuffer

  // Toolbar menu: overlay the toolbar / panel on top of the freshly rendered page.
  if (overlay != Overlay::None) {
    // The page just re-rendered under the overlay: refresh the snapshot that
    // backs panel->toolbar restores (any previous copy is stale).
    overlayPageStored = renderer.storeBwBuffer();  // a clean page: measure the bands again
    bandsDirty_ = true;
    backdropDirty_ = true;  // a frosted card frosts this page first
    // A new page: any frost on the glass is of the old one (a frosted card frosts this one with HALF).
    const bool hadFrost = frostShown_;
    frostShown_ = false;
    renderOverlay();
    if (hadFrost && !frostShown_) overlayHalf_ = true;  // the dots go
    // An open option picker rides on top of the freshly drawn panel.
    if (overlayPopup.isActive()) overlayPopup.render(renderer);
    // FAST, same as openOverlay: HALF's inverting pass flashes the sheet
    // (white, in night mode) on every repaint under an open panel. Any AA
    // residue a FAST differential leaves under the chrome has not shown in
    // practice; restore a HALF cleanup here if text ever visibly ghosts
    // through the sheet (see #2190 for the mechanism).
    pushOverlayRefresh();
  }
  const uint32_t extendLayoutAt = bobo::time::millis();
  if (overlay == Overlay::None) extendLayoutAhead();
  const uint32_t endAt = bobo::time::millis();
  const uint32_t trigger = readerperf::openAt   ? readerperf::openAt
                           : readerperf::turnAt ? readerperf::turnAt
                                                : renderAt;
  const auto rel = [trigger](const uint32_t at) { return static_cast<unsigned long>(at > trigger ? at - trigger : 0); };
  LOG_INF("PERF",
          "%s spine=%d page=%d/%d wait=%lu sec=%c:%lu load=%lu%s prewarm=%lu bw=%lu refresh=%c@%lu bwShown=%lu "
          "shown=%lu next=%lu save=%lu extend=%lu end=%lu glyphs=%u free=%u",
          readerperf::openAt ? "open" : readerperf::turnAt ? "turn" : "redraw", currentSpineIndex,
          section ? section->currentPage : -1, section ? static_cast<int>(section->pageCount) : -1, rel(renderAt),
          sectionKind, static_cast<unsigned long>(sectionMs), static_cast<unsigned long>(loadMs), prefetched ? "pf" : "",
          static_cast<unsigned long>(perfPrewarmMs_), static_cast<unsigned long>(perfBwRenderMs_),
          perfHalfRefresh_ ? 'H' : 'F', rel(perfRefreshAt_), rel(perfBwShownAt_), rel(postAt),
          static_cast<unsigned long>(prewarmNextMs), static_cast<unsigned long>(saveMs),
          static_cast<unsigned long>(endAt - extendLayoutAt), rel(endAt),
          static_cast<unsigned>(readerperf::rasterCount() - rasterAt), static_cast<unsigned>(bobo::sys::free_heap()));
  readerperf::openAt = 0;
  readerperf::turnAt = 0;
  bobo::net::readerDone();  // reader-first: the page is up, background jobs may start
}

bool EpubReaderActivity::openSection(const ReaderRenderSpec& renderSpec) {
  LOG_DBG("ERS", "Loading file: %s, index: %d", epub->getSpineItem(currentSpineIndex).href.c_str(), currentSpineIndex);
  // The idle builder was laying this item out (the next chapter, or the previous one): carry on with
  // that build. Suspending it left a short partial that was then laid out again from byte 0.
  const bool takeOver = aheadSection_ && aheadSpine_ == currentSpineIndex && aheadSection_->isBuilding() &&
                        sameLayout(aheadSpec_, renderSpec);
  if (takeOver) {
    section = std::move(aheadSection_);
    LOG_DBG("ERS", "Taking over the ahead build of spine %d at %d pages", currentSpineIndex, section->pageCount);
  } else {
    section = std::unique_ptr<Section>(new Section(epub, currentSpineIndex, renderer));
  }
  aheadSection_.reset();
  aheadSpine_ = -1;
  bobo::net::readerBusyFor(8000);  // reader-first: background TLS jobs wait while this chapter is laid out
  partialRebuildStartFailed = false;

  const bool cacheLoaded = !takeOver && section->loadSectionFile(renderSpec);
  if (cacheLoaded) {
    cachedChapterTotalPageCount = 0;
    cachedVisibleTextOffset.reset();
  }
  const bool cacheComplete = cacheLoaded && !section->isPartial();
  const bool explicitOffsetJump = pendingOffsetJump.has_value();
  const std::optional<uint32_t> offsetJump =
      explicitOffsetJump ? pendingOffsetJump
      : (pendingPageJump.has_value() || !pendingAnchor.empty() || currentSpineIndex != cachedSpineIndex)
          ? std::nullopt
          : cachedVisibleTextOffset;
  if (!cacheComplete) {
    if (section->isPartial()) {
      LOG_DBG("ERS", "Partial cache found (%d pages), resuming build...", section->pageCount);
    } else {
      LOG_DBG("ERS", "Cache not found, building...");
    }

    // A percent jump (progress bar, cloud / KOReader progress, a bookmark without an offset) lays
    // out up to its share of the chapter's bytes, like an offset jump, not the whole chapter first.
    const bool percentJump = pendingPercentJump;
    {
      const int target = pendingPageJump.has_value() ? *pendingPageJump : (nextPageNumber < 0 ? 0 : nextPageNumber);
      const bool anchorJump = !pendingAnchor.empty();

      if (section->isPartial() &&
          (anchorJump    ? section->getPageForAnchor(pendingAnchor).has_value()
           : percentJump ? section->layoutReachedFraction(pendingSpineProgress)
                         : target + PARTIAL_REBUILD_START_MARGIN < static_cast<int>(section->pageCount))) {
        LOG_DBG("ERS", "Partial covers target %d of %d; deferring extension build", target, section->pageCount);
        perfSectionKind_ = 'p';
      } else {
        const size_t spineBytes = epub->getCumulativeSpineItemSize(currentSpineIndex) -
                                  (currentSpineIndex > 0 ? epub->getCumulativeSpineItemSize(currentSpineIndex - 1) : 0);
        const bool willInflate = !section->hasHtmlCache();
        bool showPopup;
        if (anchorJump) {
          showPopup = !section->findAnchor(pendingAnchor).has_value() && spineBytes > BUILD_POPUP_BYTE_THRESHOLD;
        } else if (percentJump) {
          showPopup = !section->layoutReachedFraction(pendingSpineProgress) &&
                      (static_cast<float>(spineBytes) * pendingSpineProgress > BUILD_POPUP_BYTE_THRESHOLD ||
                       (willInflate && spineBytes > BUILD_POPUP_BYTE_THRESHOLD));
        } else {
          const bool targetAvailable = target < static_cast<int>(section->pageCount);
          showPopup = !targetAvailable &&
                      ((spineBytes > BUILD_POPUP_BYTE_THRESHOLD && willInflate) || target > BUILD_POPUP_PAGE_THRESHOLD);
        }
        if (showPopup) {
          GUI.drawPopup(renderer, tr(STR_INDEXING));
          pagesUntilFullRefresh = 1;
        }
        buildPopupPending = !showPopup;
        // Section (re)builds are the heap-hungriest path (per-word
        // allocations for the whole section). Under TTF heap pressure, shed
        // every rebuildable font cache first — dropped glyphs re-fault on
        // demand after the build. Skipped for cpfont/builtin reading: the
        // release drops the persistent advance table and mini tables, which
        // would force SD metric re-reads on every fresh chapter for no gain.
        // With PSRAM the TTF arenas live there, so releasing them frees no
        // internal heap and only makes every chapter start cold.
        if (!renderer.getTtfFonts().empty() && bobo::sys::psram_size() == 0) {
          if (auto* fcm = renderer.getFontCacheManager()) {
            fcm->releaseSdFontCaches();
          }
        }
        LOG_DBG("ERS", "Heap before section build: %u (max block %u)", (unsigned)bobo::sys::free_heap(),
                (unsigned)bobo::sys::max_alloc_heap());
        const unsigned long buildStartMs = bobo::time::millis();
        perfSectionKind_ = takeOver ? 't' : 'b';
        bool started = takeOver;  // a build taken over carries on where it is
        if (!started) {
          GfxRenderer::FrameBufferLoan loan(renderer);
          started = section->startBuild(renderSpec, [this] { showBuildPopup(); });
        }
        if (!started) {
          LOG_ERR("ERS", "Failed to start section build");
          resetSection();
          buildPopupPending = false;
          showBuildError();
          return false;
        }
        while (!section->isBuildComplete() &&
               (anchorJump               ? !section->findAnchor(pendingAnchor)
                : percentJump            ? !section->layoutReachedFraction(pendingSpineProgress)
                : offsetJump.has_value() ? !section->buildReachedVisibleTextOffset(*offsetJump)
                                         : static_cast<int>(section->pageCount) <= target)) {
          if (buildPopupPending && bobo::time::millis() - buildStartMs >= BUILD_POPUP_DEADLINE_MS) {
            showBuildPopup();
          }
          // A page target needs that page and the next one before the page goes up; the rest follows
          // after it (extendLayoutAhead, then the idle builder). Content targets go in full chunks.
          const int chunk = anchorJump || percentJump || offsetJump.has_value()
                                ? BUILD_PAGES_PER_CHUNK
                                : std::clamp(target + 2 - static_cast<int>(section->pageCount), 1, BUILD_PAGES_PER_CHUNK);
          if (!section->buildSomeMore(chunk)) {
            LOG_ERR("ERS", "Failed during incremental section build");
            resetSection();
            buildPopupPending = false;
            showBuildError();
            return false;
          }
        }
        buildPopupPending = false;
      }
    }
  } else {
    LOG_DBG("ERS", "Cache found, skipping build...");
  }

  // Older downloads have no native offset markers. Verify the quote against
  // actual cached page text, extending a partial chapter only as far as needed.
  std::optional<int> highlightPage;
  if (!pendingHighlightQuote_.empty()) {
    const auto quote = WeReadCommunity::normalized(pendingHighlightQuote_);
    int scanned = 0;
    const auto startedAt = bobo::time::millis();
    bool popupShown = false;
    while (!highlightPage) {
      while (scanned < section->pageCount) {
        auto page = section->loadPage(scanned);
        if (page && WeReadCommunity::matchQuote(WeReadReaderHighlights::pageText(*page), quote)) {
          highlightPage = scanned;
          break;
        }
        ++scanned;
      }
      if (highlightPage || (!section->isPartial() && !section->isBuilding()) || section->isBuildComplete()) break;
      if (!popupShown && bobo::time::millis() - startedAt > BUILD_POPUP_DEADLINE_MS) {
        showBuildPopup();
        popupShown = true;
      }
      if (!section->isBuilding()) {
        GfxRenderer::FrameBufferLoan loan(renderer);
        if (!section->startBuild(renderSpec, [this] { showBuildPopup(); })) break;
      }
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) break;
    }
    if (highlightPage)
      LOG_DBG("COMM", "Located quote on page %d in %lu ms", *highlightPage, bobo::time::millis() - startedAt);
    else
      LOG_ERR("COMM", "Quote not found in downloaded chapter");
    pendingHighlightQuote_.clear();
  }

  if (pendingPageJump.has_value()) {
    section->currentPage = *pendingPageJump;
    pendingPageJump.reset();
  } else {
    section->currentPage = std::max(0, nextPageNumber);
  }

  if (offsetJump.has_value()) {
    if (const auto offsetPage = section->getPageForVisibleTextOffset(*offsetJump)) {
      section->currentPage = *offsetPage;
      clearDeferredReposition();
    }
  }
  if (explicitOffsetJump) {
    clearDeferredReposition();
  }
  if (highlightPage) section->currentPage = *highlightPage;
  pendingOffsetJump.reset();

  if (!pendingAnchor.empty()) {
    const auto page = section->findAnchor(pendingAnchor);
    if (page) {
      section->currentPage = *page;
      LOG_DBG("ERS", "Resolved anchor '%s' to page %d", pendingAnchor.c_str(), *page);
    }
    pendingAnchor.clear();
  }

  if (pendingPercentJump && section->pageCount > 0) {
    section->currentPage = section->pageAtFraction(pendingSpineProgress);
    pendingPercentJump = false;
  }
  return true;
}

bool EpubReaderActivity::buildToCurrentPage(const ReaderRenderSpec& renderSpec) {
  const auto pageMissing = [this] { return section->currentPage >= static_cast<int>(section->pageCount); };
  const auto fail = [this] {
    keepReadingPosition();
    resetSection();
    showBuildError();
    return false;
  };
  const auto buildMissingPages = [&] {
    while (!section->isBuildComplete() && pageMissing()) {
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
        LOG_ERR("ERS", "Failed during incremental section build");
        return false;
      }
    }
    return true;
  };

  if (section->isPartial() && pageMissing()) {
    GUI.drawPopup(renderer, tr(STR_INDEXING));
    pagesUntilFullRefresh = 1;
  }
  while (section->isPartial() && pageMissing()) {
    if (!section->isBuilding() && !section->startBuild(renderSpec)) {
      LOG_ERR("ERS", "Failed to start partial extension build");
      return fail();
    }
    if (!buildMissingPages()) return fail();
  }
  if (section->isBuilding() && !buildMissingPages()) return fail();
  return true;
}

void EpubReaderActivity::showBuildError() {
  if (borrowed()) grantLoadFailed_.store(true);  // Hand off to the UI loop, never finish from render.
  renderer.clearScreen();
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  GUI.drawPopup(renderer, tr(STR_INDEX_FAILED));
  automaticPageTurnActive = false;
}

void EpubReaderActivity::onEndOfBookRendered() {
  automaticPageTurnActive = false;
  aaShownSpine_ = aaShownPage_ = -1;  // no book page on screen for an AA catch-up
}

bool EpubReaderActivity::backgroundBuildWanted() const {
  return section && section->isBuilding() &&
         (section->isPartial() || static_cast<int>(section->pageCount) < section->currentPage + BUILD_WINDOW_AHEAD);
}

bool EpubReaderActivity::skipLoopDelay() {
  // The main loop holds the render lock while querying this hint. A next-chapter
  // build in progress also keeps full speed: at the idle 80 MHz with a sleep between
  // steps it took several times longer.
  // Only while a step can actually run on the next pass: before, a pending build kept it on through every pass
  // buildAheadWhenIdle() returns from without building - the 800 ms after each turn or render, a busy WeRead
  // background job, a stale page buffer - and the loop spun for nothing (ESP32 yield() at 240 MHz, SiFli 10 ms
  // passes with no idle wait).
  return overlay == Overlay::None && !buildHeapPaused && (backgroundBuildWanted() || aheadSection_ != nullptr) &&
         idleBuildReady();
}

bool EpubReaderActivity::idleBuildReady() const {
  if (buildViewportWidth == 0 || !epub || pageBufferStale) return false;
  const unsigned long now = bobo::time::millis();
  if (now - lastPageTurnTime < IDLE_BUILD_AFTER_MS || now - lastRenderCompleteMs < IDLE_BUILD_AFTER_MS) return false;
  return !WeReadBackground::instance().busy();
}

namespace {
// The idle builds stop for input: a key or touch down, or a test command on the console.
bool inputWaiting() { return bobo::input::rawInputActive() || logSerial.available() > 0; }
}  // namespace

bool EpubReaderActivity::buildTickHeapGate() {
  const size_t freeHeap = bobo::sys::free_heap();
  const size_t maxBlock = bobo::sys::max_alloc_heap();
  buildHeapPaused = freeHeap < BACKGROUND_BUILD_MIN_FREE_HEAP || maxBlock < BACKGROUND_BUILD_MIN_MAX_ALLOC;
  return !buildHeapPaused;
}

void EpubReaderActivity::showBuildPopup() {
  if (!buildPopupPending || !renderer.hasFrameBuffer()) return;
  GUI.drawPopup(renderer, tr(STR_INDEXING));
  pagesUntilFullRefresh = 1;
  buildPopupPending = false;
}

// Called right after a page render, so a section is always present. A chapter still being laid
// out (read for the first time) is included: a page the build has finished is read back from its
// tmp .bin (or the partial file) like any other, so the next turn needs no SD read or cold glyphs.
void EpubReaderActivity::prewarmNextPage() {
  if (!renderer.hasFrameBuffer() ||
      bobo::sys::free_heap() <= RENDER_MIN_FREE_HEAP || bobo::sys::max_alloc_heap() <= BACKGROUND_BUILD_MIN_MAX_ALLOC ||
      (idlePrewarmSpine == currentSpineIndex && idlePrewarmPage == section->currentPage)) {
    return;
  }
  const int nextPage = section->currentPage + 1;
  if (nextPage >= static_cast<int>(section->pageCount)) return;  // not laid out yet
  idlePrewarmSpine = currentSpineIndex;
  idlePrewarmPage = section->currentPage;
  auto p = section->loadPage(nextPage);
  if (!p) return;
  if (auto* fcm = renderer.getFontCacheManager()) {
    const auto t0 = bobo::time::millis();
    auto scope = fcm->createPrewarmScope();
    p->render(renderer, SETTINGS.getReaderFontId(), 0, 0);
    scope.endScanAndPrewarm();
    LOG_DBG("ERS", "Idle prewarm: page %d in %lums", nextPage, bobo::time::millis() - t0);
  }
  prefetchedSection_ = section.get();
  prefetchedSpine_ = currentSpineIndex;
  prefetchedPageIndex_ = nextPage;
  prefetchedPage_ = std::move(p);
}

// From loop() with no input pending: the next page's glyphs (prewarmNextPage) once the reader has been still for
// NEXT_PREWARM_AFTER_MS since the last turn and render. True when it ran (the build step waits for the next pass).
bool EpubReaderActivity::prewarmNextWhenIdle() {
  if (!nextPrewarmPending_ || overlay != Overlay::None) return false;
  const unsigned long now = bobo::time::millis();
  if (now - lastPageTurnTime < NEXT_PREWARM_AFTER_MS || now - lastRenderCompleteMs < NEXT_PREWARM_AFTER_MS) return false;
  if (inputWaiting()) return false;
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock() || !section || pageBufferStale || !renderer.hasFrameBuffer()) return false;
  if (section->currentPage + 1 >= static_cast<int>(section->pageCount)) {
    // The next page is not laid out yet: asked again once the build gets there (none coming: done).
    if (!section->isBuilding()) nextPrewarmPending_ = false;
    return false;
  }
  nextPrewarmPending_ = false;
  const auto t0 = bobo::time::millis();
  prewarmNextPage();
  LOG_DBG("ERS", "Next-page prewarm (idle) %lums", static_cast<unsigned long>(bobo::time::millis() - t0));
  return true;
}

void EpubReaderActivity::foldAaShown() {
  const uint8_t shown = aaShown_.exchange(0, std::memory_order_acquire);
  if (!shown) return;
  aaCatchUp_.pageShown(aaShownAt_.load(std::memory_order_relaxed), shown == AA_SHOWN_OWED);
  aaCatchUpInFlight_ = false;
}

void EpubReaderActivity::trackAaCatchUp() {
  foldAaShown();
  // Keys and touch only: console traffic (a polling dev tool) must not keep cancelling it.
  if (aaCatchUpInFlight_ &&
      (bobo::input::wasAnyPressed() || bobo::input::wasTouchActivity() || bobo::input::rawInputActive()))
    aaInputEpoch_.fetch_add(1, std::memory_order_relaxed);
}

void EpubReaderActivity::noteAaInput() {
  aaCatchUp_.input(bobo::time::millis());
  aaInputEpoch_.fetch_add(1, std::memory_order_relaxed);
}

// From loop() with no input pending: once the reader has been still for AaCatchUp::kSettleMs, the page a quick
// turn showed B/W is shown again with its grays. True when it asked for that render.
bool EpubReaderActivity::catchUpAaWhenIdle() {
  if (!aaCatchUp_.due(bobo::time::millis()) || overlay != Overlay::None || automaticPageTurnActive) return false;
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return false;
  foldAaShown();
  if (!section || currentSpineIndex != aaShownSpine_ || section->currentPage != aaShownPage_) {
    aaCatchUp_.clear();  // the reader left that page; its next render reports what replaced it
    return false;
  }
  const bool quiet = !pageBufferStale && renderer.hasFrameBuffer() && !inputWaiting();
  if (!aaCatchUp_.poll(bobo::time::millis(), quiet)) return false;
  aaRequestEpoch_ = aaInputEpoch_.load(std::memory_order_relaxed);
  aaCatchUpInFlight_ = true;
  aaCatchUpRequested_.store(true, std::memory_order_release);
  LOG_DBG("ERS", "AA catch-up: spine %d page %d", aaShownSpine_, aaShownPage_);
  requestUpdate();
  return true;
}

// From loop() with no input pending, once the reader has been still for a moment.
void EpubReaderActivity::buildAheadWhenIdle() {
  if (aheadSection_ && bobo::sys::free_heap() < IDLE_BUILD_RELEASE_HEAP) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock()) {
      LOG_INF("ERS", "Heap short (%u): suspending the ahead build of spine %d", static_cast<unsigned>(bobo::sys::free_heap()),
              aheadSpine_);
      aheadSection_.reset();  // kept as a partial cache
      // Tried again once there is room (its partial may already be enough then).
      if (nextReadySpine_ == aheadSpine_) nextReadySpine_ = -1;
      if (prevReadySpine_ == aheadSpine_) prevReadySpine_ = -1;
      aheadSpine_ = -1;
    }
    return;
  }
  if (overlay != Overlay::None || buildViewportWidth == 0 || !epub) return;
  const unsigned long now = bobo::time::millis();
  if (now - lastPageTurnTime < IDLE_BUILD_AFTER_MS || now - lastRenderCompleteMs < IDLE_BUILD_AFTER_MS) return;
  if (WeReadBackground::instance().busy()) return;
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock() || !section || pageBufferStale) return;
  const int next = currentSpineIndex + 1;
  const int prev = currentSpineIndex - 1;
  // The neighbour the ahead slot works on: the one it holds, else the next spine item, else the previous
  // one -- turning back over a chapter start opens that chapter at its last page, and without a finished
  // layout the whole chapter was laid out then while the reader waited.
  int neighbour = aheadSection_ ? aheadSpine_ : -1;
  if (neighbour < 0 && next < epub->getSpineItemsCount() && nextReadySpine_ != next) neighbour = next;
  if (neighbour < 0 && prev >= 0 && prevReadySpine_ != prev) neighbour = prev;
  const bool currentPending = section->isBuilding() || (section->isPartial() && !partialRebuildStartFailed);
  if (!currentPending && neighbour < 0) return;
  // Finishing this chapter is the work the post-render extension would do anyway, under
  // its heap policy; a new next-item build also needs room for a parser of its own.
  if (currentPending || aheadSection_) {
    if (!buildTickHeapGate()) return;
  } else if (bobo::sys::free_heap() < IDLE_BUILD_MIN_FREE_HEAP || bobo::sys::max_alloc_heap() < IDLE_BUILD_MIN_MAX_ALLOC) {
    return;
  }

  const uint32_t loansBefore = renderer.frameBufferLoanCount();
  const unsigned long stepAt = bobo::time::millis();
  const ReaderRenderSpec spec = SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight);
  if (currentPending) {
    // The rest of this chapter first: its later pages then turn from the cache.
    if (!section->isBuilding()) {
      if (!section->startBuild(spec)) {
        partialRebuildStartFailed = true;
        LOG_ERR("ERS", "Could not resume the partial build of spine %d", currentSpineIndex);
      }
    } else if (!section->buildSomeMore(1, IDLE_BUILD_STEP_MS, inputWaiting)) {
      LOG_ERR("ERS", "Idle section build failed");
      keepReadingPosition();
      resetSection();
      requestUpdate();
      return;
    } else if (section->isBuildComplete()) {
      LOG_INF("PERF", "idle built spine=%d pages=%d free=%u", currentSpineIndex, section->pageCount,
              static_cast<unsigned>(bobo::sys::free_heap()));
      if (applyDeferredReposition()) {
        requestUpdate();
      } else if (renderer.hasFrameBuffer()) {
        prewarmNextPage();  // the next page may have been the one still missing
      }
    }
  } else if (epub->usesNativeChapters() && !highlights_.bookId().empty() &&
             !WeReadStreamer::isChapterAvailable(highlights_.bookId().c_str(), neighbour)) {
    return;
  } else if (!aheadSection_) {
    // Marked done up front: also when it is cached already or cannot build.
    (neighbour == next ? nextReadySpine_ : prevReadySpine_) = neighbour;
    aheadSpine_ = neighbour;
    auto ahead = makeUniqueNoThrow<Section>(epub, neighbour, renderer);
    if (!ahead) return;
    // Cached, or (the next item) a partial that already covers the chapter's opening: turning
    // into it is instant, and its rebuild starts from byte 0 anyway, so it waits until the reader
    // is in that chapter and near the partial's end (extendLayoutAhead). The previous item is
    // entered at its last page, which only a finished layout has.
    if (ahead->loadSectionFile(spec) &&
        (!ahead->isPartial() ||
         (neighbour == next && static_cast<int>(ahead->pageCount) >= PARTIAL_REBUILD_START_MARGIN))) {
      return;
    }
    if (!ahead->startBuild(spec)) {
      LOG_ERR("ERS", "Could not start the ahead build of spine %d", neighbour);
      return;
    }
    aheadSection_ = std::move(ahead);
    aheadSpec_ = spec;
    aheadStartedAt_ = stepAt;
    aheadMaxStepMs_ = 0;
  } else if (!aheadSection_->buildSomeMore(1, IDLE_BUILD_STEP_MS, inputWaiting)) {
    LOG_ERR("ERS", "Ahead build of spine %d failed", aheadSpine_);
    aheadSection_.reset();
  } else if (aheadSection_->isBuildComplete()) {
    LOG_INF("PERF", "ahead spine=%d pages=%d ms=%lu maxStep=%lu free=%u", aheadSpine_, aheadSection_->pageCount,
            bobo::time::millis() - aheadStartedAt_, std::max(aheadMaxStepMs_, bobo::time::millis() - stepAt),
            static_cast<unsigned>(bobo::sys::free_heap()));
    aheadSection_.reset();
  }
  aheadMaxStepMs_ = std::max(aheadMaxStepMs_, bobo::time::millis() - stepAt);
  LOG_DBG("ERS", "Idle build step %lums free=%u", bobo::time::millis() - stepAt, static_cast<unsigned>(bobo::sys::free_heap()));
  // A build step can lend the framebuffer (image probes): redraw the page it held.
  if (renderer.frameBufferLoanCount() != loansBefore) {
    pageBufferStale = true;
    requestUpdate();
  }
}

// Called at the end of a page render (the section is live), never under an open
// toolbar or panel: those repaint straight onto the page in the framebuffer.
void EpubReaderActivity::extendLayoutAhead() {
  if (WeReadBackground::instance().busy()) return;
  if (!section->isBuilding() && section->isPartial() && buildViewportWidth > 0 && !partialRebuildStartFailed &&
      section->currentPage + PARTIAL_REBUILD_START_MARGIN >= static_cast<int>(section->pageCount)) {
    const ReaderRenderSpec buildSpec = SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight);
    if (!section->startBuild(buildSpec)) {
      partialRebuildStartFailed = true;
      LOG_ERR("ERS", "Failed to start deferred partial extension build");
    } else {
      LOG_DBG("ERS", "Reader near partial watermark (%d/%d), resuming extension build", section->currentPage,
              section->pageCount);
    }
  }

  // Past the reading window the idle loop builds (buildAheadWhenIdle); right after a
  // render only a short window is extended, so the next turn is not held up.
  if (!backgroundBuildWanted() || static_cast<int>(section->pageCount) >= section->currentPage + BUILD_WINDOW_AHEAD ||
      !buildTickHeapGate()) {
    return;
  }
  // A build step can lend the framebuffer (image probes), which hands it back white while the
  // panel still shows the page; redraw so nothing is later painted over the blank buffer.
  const uint32_t loansBefore = renderer.frameBufferLoanCount();
  const bool built = section->buildSomeMore(BACKGROUND_BUILD_PAGES_PER_TICK);
  if (renderer.frameBufferLoanCount() != loansBefore) {
    pageBufferStale = true;
    requestUpdate();
  }
  if (!built) {
    LOG_ERR("ERS", "Background section build failed");
    keepReadingPosition();
    resetSection();
    requestUpdate();
  } else if (section->isBuildComplete() && applyDeferredReposition()) {
    requestUpdate();
  }
}
