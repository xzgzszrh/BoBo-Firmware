#include <BoardConfig.h>
#include <bobo/time.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalMemory.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_system.h>
#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "ReaderUtils.h"
#include "activities/weread/WeReadReadingSync.h"
#include "components/ButtonDevice.h"
#include "components/SystemTextAa.h"
#include "components/UITheme.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <bobo/sys.h>

namespace {
// 2.5.5 (SiFli soak): ONE ink canvas for every reader, allocated on the first 16-level page and then kept. Owned by each
// EpubReaderActivity before, it needed 415,872 contiguous PSRAM bytes every time a book was opened; after a few hours
// the largest free block was ~369 KB, so every page took the grey-plane path (psram_fail +1 per page) - and with it
// lost the ink4 page's ghost clean (hal_display_sifli U-09). Taken early, the block stays whole for the device's life.
// USERFIX2 system-wide text AA: the same block is the ordinary screens' canvas (components/SystemTextAa.h). They
// never draw while a book is on the stack, and every 16-level page clears it first.
#if BOBO_DISPLAY_INK4
HalMemory::PsramBuffer& sharedInkCanvas() { return SystemTextAa::canvasBuffer(); }
size_t g_sharedInkBytes = 0;

// The black-and-white page an ink pass stands for, made in place: the frame keeps its own black (rules, fills,
// the status bar's lines) and gains every glyph pixel of ink >= 5, the B/W plane's rule for a 4 bpp glyph
// (glyphBitmap::draw4, bwMinInk 5; a 2 / 1 bpp glyph's ink is a multiple of 5) -- the page the HAL's
// inkBase1() already takes the glass to show. Reader pages draw no white glyphs, the one thing the canvas
// leaves out. One pass over the frame (~1 ms) instead of laying the page out and drawing it again after the
// refresh (bw_rerender 27-45 ms under the render lock, ahead of the next page turn).
void foldInkIntoFrame(uint8_t* frame, const size_t frameBytes, const uint8_t* ink) {
  static uint8_t black[256];  // ink byte (two pixels, even x in the low nibble) -> two bits, first pixel high
  static bool ready = false;
  if (!ready) {
    for (int b = 0; b < 256; ++b) black[b] = static_cast<uint8_t>((((b & 15) >= 5) << 1) | ((b >> 4) >= 5));
    ready = true;
  }
  for (size_t i = 0; i < frameBytes; ++i) {
    const uint8_t* c = ink + 4 * i;
    frame[i] &= static_cast<uint8_t>(~((black[c[0]] << 6) | (black[c[1]] << 4) | (black[c[2]] << 2) | black[c[3]]));
  }
}
#endif
}  // namespace

void EpubReaderActivity::reserveInkCanvas(GfxRenderer& renderer) {
#if BOBO_DISPLAY_INK4
  const size_t inkBytes = static_cast<size_t>(renderer.getDisplayWidth() / 2) * renderer.getDisplayHeight();
  if (g_sharedInkBytes == inkBytes) return;
  HalMemory::PsramBuffer& canvas = sharedInkCanvas();
  canvas.reset();
  canvas = HalMemory::allocatePsram(inkBytes);
  g_sharedInkBytes = canvas ? inkBytes : 0;
  LOG_INF("ERS", "ink canvas reserved: %u bytes %s", static_cast<unsigned>(inkBytes), canvas ? "ok" : "FAILED");
#else
  (void)renderer;
#endif
}

void EpubReaderActivity::renderContents(std::unique_ptr<Page> page, const int orientedMarginTop,
                                        const int orientedMarginRight, const int orientedMarginBottom,
                                        const int orientedMarginLeft) {
  const auto t0 = bobo::time::millis();
  perfHalfRefresh_ = !aaCatchUpFrame_ && (forcedRefreshPending || pagesUntilFullRefresh <= 1);
  const int fontId = SETTINGS.getReaderFontId();
  PageLine::ruledLines = SETTINGS.textRuledLines != 0;  // 文字下划线: drawn with the page, every pass alike
  PageLine::boldText = SETTINGS.readerBoldText != 0;    // 粗体文本: likewise
  ImageBlock::clearRenderFailures();

  struct PxcSlotGuard {
    ~PxcSlotGuard() { ImageBlock::releaseRenderCache(); }
  } pxcSlotGuard;

  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
  // Scan the status bar too: a CJK book/chapter title redirected to the SD
  // fallback font joins the page's single batch prewarm instead of triggering
  // its own SD pass after the scope ends.
  renderStatusBar();
  highlights_.paint(renderer);
  scope.endScanAndPrewarm();
  const auto tPrewarm = bobo::time::millis();
  highlights_.prepare(*page, renderer, fontId, orientedMarginLeft, orientedMarginTop);

  const bool pageHasImages = page->hasImages();
  // An inline icon (a footnote's note mark, ~48 px) decodes in ~15 ms and its grays leave no
  // ghost worth a cleanup: only a picture gets the placeholder frame before it (a whole extra
  // refresh) and the cleanup refresh on the page after it.
  constexpr int kPicturePixels = 128 * 128;
  const bool pageHasPictures = pageHasImages && page->hasImagesOfAtLeast(kPicturePixels);
  const bool pageHasImagesNeedingDecode = pageHasPictures && page->hasImagesOfAtLeast(kPicturePixels, true);
  const bool manualRefreshPending = forcedRefreshPending;
  forcedRefreshPending = false;
  const bool cleanImageBasePending = manualRefreshPending || pagesUntilFullRefresh <= 1;
  const bool needsTextGrayscale = SETTINGS.textAntiAliasing && !showSlowTurnHint_ && !fastTurnFrame_;
  if (!needsTextGrayscale) aaCatchUpFrame_ = false;  // AA switched off since it was asked for: a plain redraw
#if BOBO_DISPLAY_INK4
  // 16-level text in one pass (HalDisplay::displayInk4; the single-pass page without
  // the lab timing): the glyphs go into the 4 bpp ink canvas, lines/fills stay in the 1-bit frame, and
  // one refresh shows both. Pages with images keep the grey-plane path below.
  if (needsTextGrayscale && !pageHasImages && display.supportsInk4() && !display.isInverted()) {
    const size_t inkBytes = static_cast<size_t>(renderer.getDisplayWidth() / 2) * renderer.getDisplayHeight();
    HalMemory::PsramBuffer& canvas = sharedInkCanvas();
    if (g_sharedInkBytes != inkBytes) {
      canvas.reset();  // a canvas of another size goes first (orientation change)
      canvas = HalMemory::allocatePsram(inkBytes);
      g_sharedInkBytes = canvas ? inkBytes : 0;
      if (canvas) LOG_INF("ERS", "ink canvas: %u bytes, kept for every book", static_cast<unsigned>(inkBytes));
    }
    if (uint8_t* ink = canvas.get()) {
      memset(ink, 0, inkBytes);
      renderer.setInkTarget(ink);
      page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
      renderStatusBar();
      highlights_.paint(renderer);
      renderer.setInkTarget(nullptr);
      const auto tInkRender = bobo::time::millis();
      perfPrewarmMs_ = tPrewarm - t0;
      perfBwRenderMs_ = tInkRender - tPrewarm;
      perfRefreshAt_ = tInkRender;
      // Same cadence as the grey-plane page: FAST = differential grey refresh, HALF = the periodic clean. A
      // catch-up shows the same page again: FAST, no cadence step.
      display.displayInk4(ink, aaCatchUpFrame_ ? HalDisplay::FAST_REFRESH
                                               : ReaderUtils::takeRefreshCycleMode(pagesUntilFullRefresh));
      perfBwShownAt_ = bobo::time::millis();
      // The page is on the glass. Keep "framebuffer = the B/W page" for everything that reads it
      // (toolbar storeBwBuffer/overlayPageStored, screenshots, sleep keeping the page): after an ink
      // pass the 1-bit frame holds no glyphs. Folded in from the canvas (foldInkIntoFrame); a canvas
      // of another shape than the frame is drawn again as before.
      if (inkBytes == 4 * renderer.getBufferSize()) {
        foldInkIntoFrame(renderer.getFrameBuffer(), renderer.getBufferSize(), ink);
      } else {
        page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
        renderStatusBar();
        highlights_.paint(renderer);
      }
      LOG_DBG("ERS", "Page render (ink4): prewarm=%lums ink_render=%lums display=%lums bw_fold=%lums",
              tPrewarm - t0, tInkRender - tPrewarm, perfBwShownAt_ - tInkRender, bobo::time::millis() - perfBwShownAt_);
      return;
    }
    LOG_ERR("ERS", "ink canvas allocation failed (%u bytes); grey-plane path", static_cast<unsigned>(inkBytes));
  }
#endif
  const bool needsAnyGrayscale = needsTextGrayscale || pageHasImages;
  const bool absoluteImageGrayscale = pageHasImages && display.getController() == HalDisplay::Controller::UC8279 &&
                                      renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const auto grayscale = renderer.grayscaleCapabilities(absoluteImageGrayscale ? HalDisplay::GrayscaleMode::Absolute
                                                                               : HalDisplay::GrayscaleMode::Overlay);
  bool textGraysSupported = grayscale.supported();
#if BOBO_DISPLAY_INK4
  textGraysSupported = textGraysSupported || display.supportsInk4();
#endif
  // A page shown B/W for speed owes its grays: loop() asks for them again once the reader is still.
  aaPageOwed_ = AaCatchUp::owed(SETTINGS.textAntiAliasing, fastTurnFrame_, showSlowTurnHint_, false, pageHasImages,
                                textGraysSupported);
  // Grays skipped for memory are owed once; a catch-up that hits the same wall leaves the page B/W.
  const auto oweForMemory = [&] {
    if (!aaCatchUpFrame_)
      aaPageOwed_ = AaCatchUp::owed(SETTINGS.textAntiAliasing, false, false, true, pageHasImages, textGraysSupported);
  };
  const bool tiledGrayscale = needsAnyGrayscale && grayscale.stripUploads;
  // Paper Mono only (no other panel combines): defer the B/W base activation so
  // the gray planes join it in a single waveform. Displaying the base
  // separately makes the gray pass re-drive the whole text body — a visible
  // flash on every AA page.
  const bool combinedGrayscaleBase =
      tiledGrayscale && !pageHasImages && grayscale.base == HalDisplay::GrayscaleBase::Combined;
  const bool overlapRefresh = tiledGrayscale && grayscale.asyncBase && !pageHasImages;
  auto renderGrayscalePass = [&]() {
    if (absoluteImageGrayscale || needsTextGrayscale) {
      page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    } else {
      page->renderImages(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    }
    if (absoluteImageGrayscale) {
      renderStatusBar();
      highlights_.paint(renderer);
    }
  };

  if (pageHasImagesNeedingDecode) {
    page->renderWithImagePlaceholders(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    renderStatusBar();
    highlights_.paint(renderer);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    renderer.clearScreen();
  }

  page->render(renderer, fontId, orientedMarginLeft, orientedMarginTop);
  renderStatusBar();
  highlights_.paint(renderer);
  const auto tBwRender = bobo::time::millis();
  perfPrewarmMs_ = tPrewarm - t0;
  perfBwRenderMs_ = tBwRender - tPrewarm;
  perfRefreshAt_ = tBwRender;

  if (aaCatchUpCancelled()) {
    // Input came first: the page stays on screen as it is, no refresh, still owing its grays.
    aaPageOwed_ = true;
    LOG_DBG("ERS", "AA catch-up gave way to input before its base");
    return;
  }

  if (absoluteImageGrayscale) {
    const auto baseMode = cleanImageBasePending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
    if (!renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, baseMode)) {
      LOG_ERR("ERS", "Could not start absolute image page; displaying B/W");
      ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
      return;
    }
    LOG_DBG("ERS", "UC8279 image page: absolute quality waveform");
    pagesUntilFullRefresh = 1;
  } else if (pageHasImages) {
    // Image pages use one base refresh before the grayscale pass. FAST leaves
    // the panel receptive to the gray waveform; pending cleanup still honors
    // the scheduled/manual HALF refresh.
    renderer.displayBuffer(cleanImageBasePending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    if (pageHasPictures)
      pagesUntilFullRefresh = 1;
    else  // icons only: the usual cadence (takeRefreshCycleMode)
      pagesUntilFullRefresh = cleanImageBasePending ? SETTINGS.getRefreshFrequency() : pagesUntilFullRefresh - 1;
  } else if (combinedGrayscaleBase) {
    // Stash the base without activating; displayGrayBuffer() below commits
    // base + grays as one waveform. A catch-up re-stages the page on screen:
    // FAST, no cadence step.
    if (aaCatchUpFrame_)
      renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
    else
      ReaderUtils::displayBaseWithRefreshCycle(renderer, pagesUntilFullRefresh);
  } else if (needsAnyGrayscale) {
    if (pagesUntilFullRefresh <= 1 && !aaCatchUpFrame_) {
      // A cleanup refresh settles X3 correctly only when its grayscale
      // preconditioning waveform runs before the gray planes are written.
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      renderer.preconditionGrayscale();
      pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
    } else if (overlapRefresh) {
      // A catch-up base is the page already on screen (RED holds it): FAST, no cadence step.
      if (aaCatchUpFrame_)
        renderer.displayBufferAsync(HalDisplay::FAST_REFRESH);
      else
        ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh, /*async=*/true);
    } else {
      renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
      if (!aaCatchUpFrame_) pagesUntilFullRefresh--;
    }
  } else {
    ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
  }
  const auto tDisplay = bobo::time::millis();
  perfBwShownAt_ = tDisplay;

  if (tiledGrayscale) {
    constexpr int STRIP_ROWS = 80;
    const int gh = renderer.getDisplayHeight();
    const int gwBytes = renderer.getDisplayWidthBytes();
    const size_t planeBytes = static_cast<size_t>(gwBytes) * gh;

    // Renders one gray plane in STRIP_ROWS bands. A full-plane buffer keeps every band at its
    // own offset; a one-band scratch is reused, each band going to the panel as it completes.
    // False: a catch-up gave way to input between bands.
    auto renderPlane = [&](const bool lsbPlane, uint8_t* buf, const bool fullPlane) {
      renderer.setRenderMode(lsbPlane ? GfxRenderer::GRAYSCALE_LSB : GfxRenderer::GRAYSCALE_MSB);
      for (int y = 0; y < gh; y += STRIP_ROWS) {
        if (aaCatchUpCancelled()) return false;
        const int rows = (gh - y < STRIP_ROWS) ? (gh - y) : STRIP_ROWS;
        renderer.beginStripTarget(fullPlane ? buf + static_cast<size_t>(y) * gwBytes : buf, y, rows);
        renderer.clearScreen(0x00);
        renderGrayscalePass();
        renderer.endStripTarget();
        if (!fullPlane) renderer.writeGrayscalePlaneStrip(lsbPlane, buf, y, rows);
      }
      return true;
    };
    // A catch-up that gives way to input: no gray waveform; the B/W page stays, its baseline
    // resynced (as when the scratch below is short) and its grays still owed.
    const auto abandonGray = [&] {
      renderer.setRenderMode(GfxRenderer::BW);
      renderer.waitRefreshComplete();
      renderer.cleanupGrayscaleWithFrameBuffer();
      aaPageOwed_ = true;
      LOG_DBG("ERS", "AA catch-up gave way to input");
    };

    constexpr size_t PLANE_BUF_HEADROOM = 60000;
    constexpr size_t PLANE_BUF_MAX_ALLOC_RESERVE = 16 * 1024;
    const auto planeBufFits = [planeBytes] {
      return bobo::sys::free_heap() >= planeBytes + PLANE_BUF_HEADROOM &&
             bobo::sys::max_alloc_heap() >= planeBytes + PLANE_BUF_MAX_ALLOC_RESERVE;
    };
    if (overlapRefresh && grayPlaneBytes_ != planeBytes) {
      grayPlaneBytes_ = planeBytes;
      grayLsb_ = HalMemory::allocatePsram(planeBytes);
      if (grayLsb_) grayMsb_ = HalMemory::allocatePsram(planeBytes);
    }
    auto lsbInternal =
        (!grayLsb_ && overlapRefresh && planeBufFits()) ? makeUniqueNoThrow<uint8_t[]>(planeBytes) : nullptr;
    auto msbInternal =
        (!grayMsb_ && lsbInternal && planeBufFits()) ? makeUniqueNoThrow<uint8_t[]>(planeBytes) : nullptr;
    auto* lsbPlaneBuf = grayLsb_ ? grayLsb_.get() : lsbInternal.get();
    auto* msbPlaneBuf = grayMsb_ ? grayMsb_.get() : msbInternal.get();

    if (lsbPlaneBuf) {
      if (!renderPlane(true, lsbPlaneBuf, true) || (msbPlaneBuf && !renderPlane(false, msbPlaneBuf, true))) {
        abandonGray();
        return;
      }
      const auto tGrayRender = bobo::time::millis();

      renderer.waitRefreshComplete();
      const auto tWait = bobo::time::millis();
      perfBwShownAt_ = tWait;
      if (aaCatchUpCancelled()) {
        abandonGray();
        return;
      }

      renderer.writeGrayscalePlaneStrip(true, lsbPlaneBuf, 0, gh);
      if (msbPlaneBuf) {
        renderer.writeGrayscalePlaneStrip(false, msbPlaneBuf, 0, gh);
      } else {
        if (!renderPlane(false, lsbPlaneBuf, true)) {
          abandonGray();
          return;
        }
        renderer.writeGrayscalePlaneStrip(false, lsbPlaneBuf, 0, gh);
      }
      const auto tGrayWrite = bobo::time::millis();

      renderer.setRenderMode(GfxRenderer::BW);
      renderer.displayGrayBuffer();
      const auto tGrayDisplay = bobo::time::millis();

      renderer.cleanupGrayscaleWithFrameBuffer();
      const auto tEnd = bobo::time::millis();

      LOG_DBG("ERS",
              "Page render (tiled async): prewarm=%lums bw_render=%lums display=%lums gray_render=%lums "
              "wait=%lums gray_write=%lums gray_display=%lums cleanup=%lums total=%lums (planes buffered: %d)",
              tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tGrayRender - tDisplay, tWait - tGrayRender,
              tGrayWrite - tWait, tGrayDisplay - tGrayWrite, tEnd - tGrayDisplay, tEnd - t0, msbPlaneBuf ? 2 : 1);
    } else {
      auto scratch = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(gwBytes) * STRIP_ROWS);
      renderer.waitRefreshComplete();
      perfBwShownAt_ = bobo::time::millis();
      if (!scratch) {
        LOG_ERR("ERS", "OOM: grayscale strip scratch (%d bytes); skipping AA this page", gwBytes * STRIP_ROWS);
        oweForMemory();
        if (overlapRefresh || combinedGrayscaleBase) {
          // The BW refresh ran the shadow-free async path, so controller RAM's
          // differential baseline was never rebuilt. Even with AA skipped it must
          // be re-synced from the intact BW framebuffer, or the next differential
          // update diffs against stale contents. On the combined-base path the
          // base activation is still deferred; this cleanup commits it so the
          // page reaches the panel even without its grays.
          renderer.cleanupGrayscaleWithFrameBuffer();
        }
      } else {
        if (!renderPlane(true, scratch.get(), false)) {
          abandonGray();
          return;
        }
        const auto tGrayLsb = bobo::time::millis();

        if (!renderPlane(false, scratch.get(), false)) {
          abandonGray();
          return;
        }
        const auto tGrayMsb = bobo::time::millis();

        renderer.setRenderMode(GfxRenderer::BW);
        renderer.displayGrayBuffer();
        const auto tGrayDisplay = bobo::time::millis();

        renderer.cleanupGrayscaleWithFrameBuffer();
        const auto tCleanup = bobo::time::millis();

        const auto tEnd = bobo::time::millis();
        LOG_DBG("ERS",
                "Page render (tiled): prewarm=%lums bw_render=%lums display=%lums gray_lsb=%lums "
                "gray_msb=%lums gray_display=%lums cleanup=%lums total=%lums",
                tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tGrayLsb - tDisplay, tGrayMsb - tGrayLsb,
                tGrayDisplay - tGrayMsb, tCleanup - tGrayDisplay, tEnd - t0);
      }
    }
  } else {
    if (needsAnyGrayscale) {
      if (!renderer.storeBwBuffer()) {
        LOG_ERR("ERS", "Failed to store BW buffer for grayscale render; skipping grayscale this page");
        if (absoluteImageGrayscale) renderer.setRenderMode(GfxRenderer::BW);
        oweForMemory();
        return;
      }
      const auto tBwStore = bobo::time::millis();

      renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
      renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
      renderGrayscalePass();
      renderer.copyGrayscaleLsbBuffers();
      const auto tGrayLsb = bobo::time::millis();

      renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
      renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
      renderGrayscalePass();
      renderer.copyGrayscaleMsbBuffers();
      const auto tGrayMsb = bobo::time::millis();

      renderer.displayGrayBuffer();
      const auto tGrayDisplay = bobo::time::millis();
      renderer.setRenderMode(GfxRenderer::BW);
      renderer.restoreBwBuffer();
      const auto tBwRestore = bobo::time::millis();

      const auto tEnd = bobo::time::millis();
      LOG_DBG("ERS",
              "Page render: prewarm=%lums bw_render=%lums display=%lums bw_store=%lums "
              "gray_lsb=%lums gray_msb=%lums gray_display=%lums bw_restore=%lums total=%lums",
              tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tBwStore - tDisplay, tGrayLsb - tBwStore,
              tGrayMsb - tGrayLsb, tGrayDisplay - tGrayMsb, tBwRestore - tGrayDisplay, tEnd - t0);
    } else {
      const auto tEnd = bobo::time::millis();
      LOG_DBG("ERS", "Page render: prewarm=%lums bw_render=%lums display=%lums total=%lums", tPrewarm - t0,
              tBwRender - tPrewarm, tDisplay - tBwRender, tEnd - t0);
    }
  }
}

void EpubReaderActivity::renderStatusBar() const {
  communityFooter_ = {};
  if (showSlowTurnHint_) {
    // Paint in the existing footer, within this page's refresh. No popup,
    // timer-driven refresh, or wait is added to an already busy reader.
    const auto& metrics = UITheme::getInstance().getMetrics();
    const int height = renderer.getLineHeight(SMALL_FONT_ID) + ui::pick(6, 8);
    const int y = renderer.getScreenHeight() - height - metrics.statusBarVerticalMargin;
    renderer.fillRect(0, y, renderer.getScreenWidth(), height, false);
    renderer.drawCenteredText(SMALL_FONT_ID, y + ui::pick(3, 4), tr(STR_WR_SLOW_TURN), true, EpdFontFamily::BOLD);
    return;
  }
  // 安静 (主题与设置): the page without its footer. Only not drawn: the layout keeps its room,
  // so switching the theme needs no new layout.
  if (SETTINGS.readerFocusChrome) return;
  // Only drawn by renderBook() / renderContents(), with the section live.
  const int currentPage = section->currentPage + 1;
  const float pageCount = section->estimatedTotalPages();
  const float sectionChapterProg = (pageCount > 0) ? (static_cast<float>(currentPage) / pageCount) : 0;
  const float bookProgress = epub->calculateProgress(currentSpineIndex, sectionChapterProg) * 100;

  std::string title;
  int textYOffset = 0;
  const auto sb = SETTINGS.statusBarSpec();

  if (automaticPageTurnActive) {
    title = tr(STR_AUTO_TURN_ENABLED) + std::to_string(60 * 1000 / pageTurnDuration);
    const uint8_t statusBarHeight = UITheme::getInstance().getStatusBarHeight();
    if (statusBarHeight == 0 || statusBarHeight == UITheme::getInstance().getProgressBarHeight()) {
      textYOffset += UITheme::getInstance().getMetrics().statusBarVerticalMargin;
    }
  } else if (sb.titleMode == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE) {
    title = currentChapterTitle();
  } else if (sb.titleMode == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE) {
    title = epub->getTitle();
  }

  const int stripH = buttonui::kEnabled ? ui::px(40) : 0;
  GUI.drawStatusBar(renderer, bookProgress, currentPage, pageCount, title, stripH, textYOffset, true,
                    currentPageBookmarked, section->isBuilding());
  if constexpr (buttonui::kEnabled) {
    // Light dashed guide strip over the four front keys (书架 / 目录 / 书签 / 设置).
    if (renderer.getRenderMode() == GfxRenderer::BW || renderer.grayPlanesAreAbsolute()) {
      int viewTop = 0, viewRight = 0, viewBottom = 0, viewLeft = 0;
      renderer.getOrientedViewableTRBL(&viewTop, &viewRight, &viewBottom, &viewLeft);
      const int w = renderer.getScreenWidth();
      const int top = renderer.getScreenHeight() - viewBottom - stripH;
      renderer.fillRect(0, top, w, stripH, false);
      const int dash = ui::px(6), step = ui::px(10);
      for (int x = ui::px(16); x < w - ui::px(16); x += step) {
        renderer.fillRect(x, top, std::min(dash, w - ui::px(16) - x), 1, true);
      }
      const char* labels[4] = {tr(STR_TAB_SHELF), tr(STR_TOOL_CONTENTS), tr(STR_BOOKMARK_OPTION), tr(STR_SET3_TITLE)};
      const int cellW = w / 4;
      const int textY = top + (stripH - renderer.getLineHeight(SMALL_FONT_ID)) / 2;
      for (int i = 0; i < 4; ++i) {
        const std::string fitted = renderer.truncatedText(SMALL_FONT_ID, labels[i], cellW - ui::px(8));
        const int tw = renderer.getTextWidth(SMALL_FONT_ID, fitted.c_str());
        renderer.drawText(SMALL_FONT_ID, i * cellW + (cellW - tw) / 2, textY, fitted.c_str(), true);
      }
    }
  }
  if (highlights_.enabled() && !WeReadReadingSync::activeBook() &&
      sb.titleMode == CrossPointSettings::HIDE_TITLE && UITheme::getInstance().getStatusBarHeight() > 0) {
    const char* label = tr(STR_COMM_HIGHLIGHTS);
    const int width = renderer.getTextWidth(SMALL_FONT_ID, label), height = renderer.getLineHeight(SMALL_FONT_ID);
    const int x = (renderer.getScreenWidth() - width) / 2, y = renderer.getScreenHeight() - height - ui::pick(5, 6);
    renderer.fillRect(x - ui::pick(4, 6), y, width + ui::pick(8, 12), height, false);
    renderer.drawText(SMALL_FONT_ID, x, y, label);
    communityFooter_ = {x - ui::pick(4, 6), y, width + ui::pick(8, 12), height};
  }
}
