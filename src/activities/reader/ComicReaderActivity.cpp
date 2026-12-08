#include "ComicReaderActivity.h"
#include <bobo/time.h>
#include <Arduino.h>
#include <Epub/converters/DirectPixelWriter.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalMemory.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_system.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "ReaderUtils.h"
#include "components/Frost.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "reading/ComicBooks.h"
#include "reading/LocalShelfSource.h"
#include <bobo/sys.h>
namespace {
using Progress = reading::comics::Progress;
using readerchrome::Hit;
// A comic's flags beyond the shared record: right-to-left page order (manga).
constexpr uint8_t kRtl = 4;

// The first page may wait for the decode task to come up; later ones are
// usually decoded ahead.
constexpr uint32_t kFirstPageWaitMs = 30000;
constexpr uint32_t kPageWaitMs = 20000;
// The page on screen again for a card's backdrop: decoded already, unless the cache let it go.
constexpr uint32_t kBackdropWaitMs = 1500;
// Progress is written once the page has stayed put this long.
constexpr uint32_t kSaveDelayMs = 1500;
// A long press on a page key skips this many pages (the reader's chapter skip).
constexpr int kLongSkipPages = 10;
// Band height when no whole gray plane fits in memory (the EPUB reader's).
constexpr int kStripRows = 80;
// Three decoded pages (previous, current, next) only with this much PSRAM
// left over; two otherwise.
constexpr size_t kThirdSlotHeadroom = 2u * 1024 * 1024;
// The chrome's button cursor (readerchrome::ChromeModel::focus): ✕, 跳转, ⋯.
constexpr int kChromeCursor[] = {0, 2, 3};
constexpr int kChromeCursorCount = static_cast<int>(sizeof(kChromeCursor) / sizeof(kChromeCursor[0]));

// How a page's levels reach a pass: as they are (the B/W base marks every
// non-white pixel, the gray planes then lighten them) or, with no gray
// waveform (night mode), ordered-dithered to black and white.
enum class Blit : uint8_t { Levels, Dither };

void blit(GfxRenderer& renderer, const comic::PageRaster& raster, const int x0, const int y0, const Blit mode) {
  static constexpr uint8_t kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  static constexpr uint8_t kInk[4] = {16, 11, 5, 0};  // black, dark, light, white: share of 16 inked
  DirectPixelWriter pw;
  pw.init(renderer);
  const size_t rowBytes = raster.bytesPerRow();
  for (int row = 0; row < raster.height; ++row) {
    const uint8_t* src = raster.pixels + row * rowBytes;
    const int y = y0 + row;
    pw.beginRow(y);
    int colStart = 0, colEnd = 0;
    pw.bandColRange(x0, raster.width, colStart, colEnd);
    for (int col = colStart; col < colEnd; ++col) {
      uint8_t level = (src[col >> 2] >> (6 - ((col & 3) << 1))) & 3;
      if (mode == Blit::Dither) level = kBayer[y & 3][(x0 + col) & 3] < kInk[level] ? 0 : 3;
      pw.writePixel(x0 + col, level);
    }
  }
}
}  // namespace

ComicReaderActivity::ComicReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string path,
                                         const bool allowFastInitialRefresh)
    : ReaderActivity("ComicReader", renderer, mappedInput, std::move(path), allowFastInitialRefresh) {}

ComicReaderActivity::~ComicReaderActivity() { cache_.end(); }

comic::Tone ComicReaderActivity::tone() const {
  return (flags_ & Progress::kMono) ? comic::Tone::Mono : comic::Tone::Gray;
}

void ComicReaderActivity::applyInitialOrientation() { applyOrientation(); }

// The reader's orientation, a quarter turn further when the book is rotated.
void ComicReaderActivity::applyOrientation() {
  appliedOrientation_ = SETTINGS.orientation;
  uint8_t orientation = SETTINGS.orientation;
  if (flags_ & Progress::kRotate) orientation = (orientation + 1) % CrossPointSettings::ORIENTATION_COUNT;
  ReaderUtils::applyOrientation(renderer, orientation);
}

// Pages fit the viewable area (inside the bezel) of the current orientation.
void ComicReaderActivity::reconfigure() {
  int top = 0, right = 0, bottom = 0, left = 0;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  boxX_ = left;
  boxY_ = top;
  boxW_ = std::max(1, renderer.getScreenWidth() - left - right);
  boxH_ = std::max(1, renderer.getScreenHeight() - top - bottom);
  cache_.configure(boxW_, boxH_, tone());
}

bool ComicReaderActivity::loadBook() {
  const uint32_t t0 = bobo::time::millis();
  book_ = makeUniqueNoThrow<comic::ComicBook>(bookPath);
  if (!book_ || !book_->load()) {
    LOG_ERR("COMIC", "Cannot open %s", privateGrant() ? "private comic" : bookPath.c_str());
    book_.reset();
    return false;
  }
  pageCount_ = static_cast<int>(book_->pageCount());
  if (privateGrant() && restoredPercent_ >= 0 && pageCount_ > 0)
    currentPage_ = int((int64_t(pageCount_) * restoredPercent_ + 99) / 100);  // First page in the saved percent.
  Progress saved;
  if (!privateGrant() && reading::comics::loadProgress(bookPath, saved)) {
    flags_ = saved.flags;
    currentPage_ = std::clamp<int>(saved.page, 0, pageCount_ - 1);
  }
  applyOrientation();

  const int width = renderer.getScreenWidth(), height = renderer.getScreenHeight();
  const auto psram = HalMemory::getPsramHeap();
  const size_t need = static_cast<size_t>(width) * height + 3 * comic::PageRaster::bytesFor(width, height);
  const int slots = psram.freeBytes >= need + kThirdSlotHeadroom ? 3 : 2;
  if (!cache_.begin(book_.get(), width, height, slots)) {
    book_.reset();
    return false;
  }
  // One whole gray plane lets each plane go to the panel in a single pass;
  // without it the planes are drawn in bands.
  planeBytes_ = static_cast<size_t>(renderer.getDisplayWidthBytes()) * renderer.getDisplayHeight();
  plane_ = HalMemory::allocatePsram(planeBytes_);
  reconfigure();
  cache_.prefetch(currentPage_);
  const auto after = HalMemory::getPsramHeap();
  LOG_INF("COMIC", "open %s: %d pages, at %d, %d slots, %u ms; heap free=%u max=%u; psram free=%u -> %u",
          privateGrant() ? "private comic" : bookPath.c_str(), pageCount_, currentPage_ + 1, cache_.slotCount(), static_cast<unsigned>(bobo::time::millis() - t0),
          static_cast<unsigned>(bobo::sys::free_heap()), static_cast<unsigned>(bobo::sys::max_alloc_heap()),
          static_cast<unsigned>(psram.freeBytes), static_cast<unsigned>(after.freeBytes));
  return true;
}

std::string ComicReaderActivity::getBookTitle() const {
  if (book_) return book_->title();
  const size_t slash = bookPath.find_last_of('/');
  return slash == std::string::npos ? bookPath : bookPath.substr(slash + 1);
}

std::string ComicReaderActivity::getBookThumbBmpPath() const {
  return reading::LocalShelfSource::coverPathFor(bookPath);
}

bool ComicReaderActivity::pageTurn(const bool isForward) {
  if (!book_) return false;
  if (isForward) {
    if (currentPage_ >= pageCount_) return false;
    ++currentPage_;  // past the last page: the end page
  } else {
    if (currentPage_ <= 0) return false;
    --currentPage_;
  }
  noteMoved(isForward ? 1 : -1);
  return true;
}

bool ComicReaderActivity::skipPages(const int amount) {
  if (!book_) return false;
  const int target = std::clamp(currentPage_ + amount, 0, pageCount_ - 1);
  if (target == currentPage_) return false;
  currentPage_ = target;
  noteMoved(amount > 0 ? 1 : -1);
  return true;
}

bool ComicReaderActivity::isAtEndOfBook() const { return book_ && currentPage_ >= pageCount_; }

void ComicReaderActivity::onReturnFromEndOfBook() {
  currentPage_ = std::max(0, pageCount_ - 1);
  noteMoved(-1);
}

void ComicReaderActivity::onEndOfBookRendered() {
  pageGray_ = false;
  // The end page went out without the overlay (a forced refresh under it): the loop drops it.
  if (overlay_ != Overlay::None) overlayLost_.store(true);
  saveProgress(/*finished=*/true);
}

void ComicReaderActivity::noteMoved(const int direction) {
  direction_ = direction;
  progressDirty_ = true;
  movedAt_ = bobo::time::millis();
}

void ComicReaderActivity::saveProgress(const bool finished) {
  if (privateGrant()) {
    progressDirty_ = false;
    return;
  }
  if (!book_ || pageCount_ <= 0) return;
  Progress progress;
  progress.page = static_cast<uint16_t>(finished ? pageCount_ : std::clamp(currentPage_, 0, pageCount_ - 1));
  progress.total = static_cast<uint16_t>(pageCount_);
  progress.flags = flags_;
  if (!reading::comics::saveProgress(bookPath, progress))
    LOG_ERR("COMIC", "Cannot save progress (page %d)", progress.page);
  progressDirty_ = false;
}

void ComicReaderActivity::renderBook() {
  if (!book_) return;
  // An overlay refresh still running ends before the framebuffer is drawn again; the page it kept is stale.
  settleOverlayRefresh();
  discardOverlayPage();
  const int page = std::clamp(currentPage_, 0, pageCount_ - 1);
  const uint32_t t0 = bobo::time::millis();
  const bool firstPage = !firstPageShown();
  comic::DecodeStats stats;
  bool cached = false;
  const comic::PageRaster* raster = cache_.acquire(page, firstPage ? kFirstPageWaitMs : kPageWaitMs, &stats, &cached);
  const uint32_t tReady = bobo::time::millis();
  if (!raster) {
    if (borrowed()) grantLoadFailed_.store(true);
    if (overlay_ != Overlay::None) overlayLost_.store(true);
    showError();
    markPageRendered();
    return;
  }
  // The next page decodes on the other core while this one refreshes.
  cache_.prefetch(page + direction_);
  if (overlay_ != Overlay::None) {
    // The page drawn again under the chrome or a card (a forced refresh, waking): black and white, a gray
    // page dithered (its grays come back when the overlay closes), the overlay over it, one HALF refresh.
    const bool grayTone = raster->tone == comic::Tone::Gray;
    pageGray_ = grayTone && renderer.grayscaleCapabilities().supported();
    paintPage(*raster, grayTone);
    cache_.release();
    grayOnPanel_ = false;
    overlayPageStored_ = renderer.storeBwBuffer();
    storedDithered_ = overlayPageStored_ && grayTone;
    bandsDirty_ = true;
    backdropDirty_ = true;
    frostShown_ = false;
    overlayHalf_ = true;
    renderOverlay();
    pushOverlayRefresh();
    markPageRendered();
    return;
  }
  show(*raster);
  cache_.release();
  const uint32_t tShown = bobo::time::millis();
  markPageRendered();
  LOG_INF("COMIC", "show %d/%d: ready %u ms (%s), display %u ms, total %u ms; heap free=%u max=%u psram=%u", page + 1,
          pageCount_, static_cast<unsigned>(tReady - t0), cached ? "decoded ahead" : "decoded now",
          static_cast<unsigned>(tShown - tReady), static_cast<unsigned>(tShown - t0),
          static_cast<unsigned>(bobo::sys::free_heap()), static_cast<unsigned>(bobo::sys::max_alloc_heap()),
          static_cast<unsigned>(HalMemory::getPsramHeap().freeBytes));
}

void ComicReaderActivity::pagePosition(const comic::PageRaster& raster, int& x, int& y) const {
  x = boxX_ + std::max(0, (boxW_ - raster.width) / 2);
  y = boxY_ + std::max(0, (boxH_ - raster.height) / 2);
}

void ComicReaderActivity::paintPage(const comic::PageRaster& raster, const bool dithered) {
  int x = 0, y = 0;
  pagePosition(raster, x, y);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  blit(renderer, raster, x, y, dithered ? Blit::Dither : Blit::Levels);
  drawPageNumber(raster, x, y);
}

// The reader's image-page sequence (EpubReaderActivityPageRender.cpp, a page
// with a picture): the B/W base, HALF when gray is on the panel from the page
// before or the cleanup cadence is due, then the gray planes.
void ComicReaderActivity::show(const comic::PageRaster& raster) {
  int x = 0, y = 0;
  pagePosition(raster, x, y);
  const bool gray = raster.tone == comic::Tone::Gray && renderer.grayscaleCapabilities().supported();
  const bool clean = forcedRefreshPending || grayOnPanel_ || pagesUntilFullRefresh <= 1;
  forcedRefreshPending = false;

  paintPage(raster, raster.tone == comic::Tone::Gray && !gray);
  if (clean) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    --pagesUntilFullRefresh;
  }
  if (gray) grayPass(raster, x, y);
  grayOnPanel_ = gray;
  pageGray_ = gray;
}

void ComicReaderActivity::grayPass(const comic::PageRaster& raster, const int x, const int y) {
  if (renderer.grayscaleCapabilities().stripUploads) {
    // Planes go straight to the controller; the B/W framebuffer stays intact.
    const int planeRows = renderer.getDisplayHeight();
    const int rowBytes = renderer.getDisplayWidthBytes();
    const auto drawPlane = [&](const bool lsb, uint8_t* buffer, const int bandRows, const bool wholePlane) {
      renderer.setRenderMode(lsb ? GfxRenderer::GRAYSCALE_LSB : GfxRenderer::GRAYSCALE_MSB);
      for (int top = 0; top < planeRows; top += bandRows) {
        const int rows = std::min(bandRows, planeRows - top);
        renderer.beginStripTarget(wholePlane ? buffer + static_cast<size_t>(top) * rowBytes : buffer, top, rows);
        renderer.clearScreen(0x00);
        blit(renderer, raster, x, y, Blit::Levels);
        renderer.endStripTarget();
        if (!wholePlane) renderer.writeGrayscalePlaneStrip(lsb, buffer, top, rows);
      }
    };
    renderer.waitRefreshComplete();
    if (plane_ && planeBytes_ >= static_cast<size_t>(rowBytes) * planeRows) {
      for (const bool lsb : {true, false}) {
        drawPlane(lsb, plane_.get(), planeRows, true);
        renderer.writeGrayscalePlaneStrip(lsb, plane_.get(), 0, planeRows);
      }
    } else {
      auto scratch = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(rowBytes) * kStripRows);
      if (!scratch) {
        LOG_ERR("COMIC", "OOM: gray strip (%d bytes); page stays black and white", rowBytes * kStripRows);
        renderer.setRenderMode(GfxRenderer::BW);
        return;
      }
      drawPlane(true, scratch.get(), kStripRows, false);
      drawPlane(false, scratch.get(), kStripRows, false);
    }
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.displayGrayBuffer();
    renderer.cleanupGrayscaleWithFrameBuffer();
    return;
  }
  if (!renderer.storeBwBuffer()) {
    LOG_ERR("COMIC", "No memory for the B/W copy; page stays black and white");
    return;
  }
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.clearScreen(0x00);
    renderer.setRenderMode(mode);
    blit(renderer, raster, x, y, Blit::Levels);
    if (mode == GfxRenderer::GRAYSCALE_LSB)
      renderer.copyGrayscaleLsbBuffers();
    else
      renderer.copyGrayscaleMsbBuffers();
  }
  renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.restoreBwBuffer();
}

// "12 / 180" under the page, only where the page leaves room for it.
void ComicReaderActivity::drawPageNumber(const comic::PageRaster& raster, const int x, const int y) {
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const int room = boxY_ + boxH_ - (y + raster.height);
  if (room < lineHeight + ui::pick(2, 3)) return;
  char text[24];
  snprintf(text, sizeof(text), "%d / %d", currentPage_ + 1, pageCount_);
  const int width = renderer.getTextWidth(SMALL_FONT_ID, text);
  renderer.drawText(SMALL_FONT_ID, boxX_ + boxW_ - width - ui::pick(8, 10), y + raster.height + (room - lineHeight) / 2,
                    text, true);
  (void)x;
}

void ComicReaderActivity::showError() {
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  char text[48];
  snprintf(text, sizeof(text), tr(STR_COMIC_PAGE_FMT), currentPage_ + 1, pageCount_);
  renderer.drawCenteredText(UI_12_FONT_ID, renderer.getScreenHeight() / 2 - renderer.getLineHeight(UI_12_FONT_ID),
                            tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(UI_10_FONT_ID, renderer.getScreenHeight() / 2 + ui::pick(8, 10), text);
  renderer.displayBuffer(grayOnPanel_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  grayOnPanel_ = false;
  pageGray_ = false;
}

void ComicReaderActivity::loop() {
  if (!book_ || grantLoadFailed_.load()) {
    leaveBook(bobo::svc::ReaderOutcome::Failed);
    return;
  }
  rememberBookOnceRendered();
  if (progressDirty_ && bobo::time::millis() - movedAt_ >= kSaveDelayMs) saveProgress();

  // The control center turned the screen while the book was open (any overlay goes: it was laid out for
  // the old orientation).
  if (appliedOrientation_ != SETTINGS.orientation) {
    {
      RenderLock lock;
      settleOverlayRefresh();
      dropOverlayState();
      discardOverlayPage();
      applyOrientation();
      reconfigure();
      forcedRefreshPending = true;
    }
    requestUpdate();
    return;
  }
  if (overlayLost_.exchange(false)) {
    RenderLock lock;
    settleOverlayRefresh();
    dropOverlayState();
    discardOverlayPage();
  }
  if (overlay_ != Overlay::None) {
    handleOverlayInput();
    return;
  }

  const bool rtl = (flags_ & kRtl) != 0;
  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput, rtl);
  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || touchMenu ||
      mappedInput.homeButtonAction() == HomeButtonAction::ReaderMenu) {
    if (touchMenu) haptic_feedback::touchAction();
    // The page is on screen and in the framebuffer: the chrome goes over it.
    if (firstPageShown()) openOverlay(Overlay::Chrome);
    return;
  }
  if (handleBackNavigation()) return;

  auto [prev, next, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prev = prev || touch.prev;
  next = next || touch.next;
  if (!prev && !next) return;
  if (handleEndOfBookPageTurn(prev, next)) return;
  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool longPress = !fromTilt && heldMs >= ReaderUtils::SKIP_HOLD_MS &&
                         SETTINGS.longPressButtonBehavior == CrossPointSettings::CHAPTER_SKIP;
  const bool moved = longPress ? skipPages(next ? kLongSkipPages : -kLongSkipPages) : pageTurn(next);
  if (moved && (touch.prev || touch.next)) haptic_feedback::touchAction(longPress);
  if (moved) requestUpdate();
}

int ComicReaderActivity::pagePermille(const int page) const {
  return pageCount_ > 1 ? std::clamp(page, 0, pageCount_ - 1) * 1000 / (pageCount_ - 1) : 0;
}

int ComicReaderActivity::pageAtPermille(const int permille) const {
  return pageCount_ > 1 ? (std::clamp(permille, 0, 1000) * (pageCount_ - 1) + 500) / 1000 : 0;
}

void ComicReaderActivity::goToPage(const int page) {
  const int target = std::clamp(page, 0, std::max(0, pageCount_ - 1));
  if (target == currentPage_) {
    closeOverlay();
    return;
  }
  currentPage_ = target;
  noteMoved(1);  // reading goes on forward from there
  leaveOverlay();
}

// --- The overlay: the chrome over the page, 跳转到 and 更多 over the frosted page ---------------------
// The EPUB reader's (EpubReaderActivityToolbar.cpp): the chrome is painted over the page in the
// framebuffer (kept with storeBwBuffer) and pushed FAST; a card frosts the page first (ui::frost) and goes
// out HALF. A gray page is the B/W base in the framebuffer (every gray black): where the whole glass
// changes (a frosted card, the chrome after a card) it is painted dithered instead, and closing shows the
// page again with its gray planes.

void ComicReaderActivity::discardOverlayPage() {
  storedDithered_ = false;
  if (!overlayPageStored_) return;
  renderer.discardStoredBwBuffer();
  overlayPageStored_ = false;
}

void ComicReaderActivity::dropOverlayState() {
  overlay_ = Overlay::None;
  toolbarUi_.reset();  // the tap table and its props, only needed while open
  frostShown_ = false;
  overlayHalf_ = false;
  cursorShown_ = false;
}

// FAST, or HALF when the whole backdrop changed. Deferred where the panel allows it (the loop keeps polling
// input while the waveform runs). Caller holds the RenderLock.
void ComicReaderActivity::pushOverlayRefresh() {
  const auto mode = overlayHalf_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
  overlayHalf_ = false;
  if (renderer.supportsAsyncRefresh()) {
    renderer.displayBufferAsync(mode);
    overlayRefreshPending_ = true;
  } else {
    renderer.displayBuffer(mode);
  }
}

// Wait out a deferred overlay refresh and reseed the panel's baseline from the framebuffer. Caller holds
// the RenderLock.
void ComicReaderActivity::settleOverlayRefresh() {
  if (!overlayRefreshPending_) return;
  overlayRefreshPending_ = false;
  renderer.cleanupGrayscaleWithFrameBuffer();
}

bool ComicReaderActivity::frostBackdrop() {
  if (!SETTINGS.frostedPopups) return false;
  if (!ui::frost::frostScreen(renderer)) return false;
  frostShown_ = true;
  overlayHalf_ = true;
  return true;
}

bool ComicReaderActivity::restoreCleanPage(const bool wholeGlass) {
  const bool dithered = wholeGlass && pageGray_ && !isAtEndOfBook();
  if (overlayPageStored_ && (storedDithered_ || !dithered)) {
    // No baseline resync: the glass still shows the overlay, the differential must erase it.
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    overlayPageStored_ = renderer.storeBwBuffer();
    if (!overlayPageStored_) storedDithered_ = false;
    bandsDirty_ = true;
    return false;
  }
  // Painted from the decoded page: dithered, or (no stored copy) its B/W base.
  const comic::PageRaster* raster = isAtEndOfBook() || pageCount_ <= 0
                                        ? nullptr
                                        : cache_.acquire(std::clamp(currentPage_, 0, pageCount_ - 1), kBackdropWaitMs);
  if (!raster) {
    if (overlayPageStored_) {
      renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
      overlayPageStored_ = renderer.storeBwBuffer();
      if (!overlayPageStored_) storedDithered_ = false;
      bandsDirty_ = true;
    }
    return false;
  }
  paintPage(*raster, dithered);
  cache_.release();
  discardOverlayPage();
  overlayPageStored_ = renderer.storeBwBuffer();
  storedDithered_ = overlayPageStored_ && dithered;
  bandsDirty_ = true;
  return true;
}

void ComicReaderActivity::openOverlay(const Overlay target) {
  mappedInput.resetHomeButtonInput();
  RenderLock lock;  // the render task draws the overlay over a page it renders
  settleOverlayRefresh();
  const Overlay previous = overlay_;
  if (!toolbarUi_) {
    toolbarUi_ = makeUniqueNoThrow<ReaderToolbarUi>(renderer);
    if (!toolbarUi_) {
      LOG_ERR("COMIC", "OOM: reader chrome");
      dropOverlayState();
      discardOverlayPage();
      return;
    }
    toolbarUi_->begin();
  }
  overlay_ = target;
  // Buttons show a cursor from the start; touch boards only once a button moves it.
  cursorShown_ = !mappedInput.hasTouch();
  switch (target) {
    case Overlay::Chrome:
      if (previous == Overlay::None) chromeFocus_ = 2;  // on 跳转
      break;
    case Overlay::Jump:
      jumpPage_ = std::clamp(currentPage_ + 1, 1, std::max(1, pageCount_));
      jumpTyped_ = false;
      focusHit_ = Hit::JumpGo;
      focusIndex_ = 0;
      break;
    case Overlay::More:
      buildMoreRows();
      focusHit_ = Hit::MoreRow;
      focusIndex_ = 0;
      break;
    default:
      break;
  }

  if (previous == Overlay::None) {
    // The page is on screen and in the framebuffer: kept, the overlay painted straight onto it.
    discardOverlayPage();
    overlayPageStored_ = renderer.storeBwBuffer();
    bandsDirty_ = true;
  }
  // The whole glass changes under a frosted card, and under the chrome after a card; over the page as it
  // is, the chrome changes only its bands.
  const bool card = target != Overlay::Chrome;
  const bool wholeGlass =
      card ? SETTINGS.frostedPopups != 0 : previous != Overlay::None && previous != Overlay::Chrome;
  if ((previous != Overlay::None || wholeGlass) && restoreCleanPage(wholeGlass)) overlayHalf_ = true;
  if (frostShown_) {
    frostShown_ = false;  // the dots go; a card frosts the clean page again
    overlayHalf_ = true;
  }
  backdropDirty_ = true;
  renderOverlay();
  pushOverlayRefresh();
}

void ComicReaderActivity::closeOverlay() {
  mappedInput.resetHomeButtonInput();
  bool restored = false;
  {
    RenderLock lock;
    settleOverlayRefresh();
    const bool half = frostShown_;
    dropOverlayState();
    if (overlayPageStored_ && !pageGray_) {
      renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
      overlayPageStored_ = false;
      storedDithered_ = false;
      renderer.displayBuffer(half ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
      restored = true;
    } else {
      // A gray page (or none kept): shown again, its gray planes with it; HALF clears the frost.
      discardOverlayPage();
      if (half) renderer.promoteNextRefresh(HalDisplay::HALF_REFRESH);
    }
  }
  if (!restored) requestUpdate();
}

void ComicReaderActivity::leaveOverlay() {
  mappedInput.resetHomeButtonInput();
  {
    RenderLock lock;
    settleOverlayRefresh();
    if (frostShown_) renderer.promoteNextRefresh(HalDisplay::HALF_REFRESH);  // the dots go
    dropOverlayState();
    discardOverlayPage();
  }
  requestUpdate();
}

void ComicReaderActivity::buildMoreRows() {
  moreRowCount_ = 0;
  moreRows_[moreRowCount_++] = MoreAction::Tone;
  moreRows_[moreRowCount_++] = MoreAction::Rotate;
  moreRows_[moreRowCount_++] = MoreAction::Rtl;
  if (currentPage_ > 0) moreRows_[moreRowCount_++] = MoreAction::FirstPage;
}

// Under the RenderLock (the loop task's overlay steps, or renderBook()).
void ComicReaderActivity::renderOverlay() {
  if (!toolbarUi_) return;
  // The chrome's band edges end in gaps of the page: measured on the clean page only.
  const bool pageClean = bandsDirty_;
  bandsDirty_ = false;
  const int total = std::max(1, pageCount_);
  const int page = std::clamp(currentPage_, 0, total - 1);
  const Hit cursor = cursorShown_ ? focusHit_ : Hit::None;
  switch (overlay_) {
    case Overlay::Chrome: {
      // ✕ and the title over "12 / 214" on top; 跳转, the track over the pages (6%) and ⋯ below.
      const std::string title = getBookTitle();
      char position[32];
      snprintf(position, sizeof(position), "%d / %d", page + 1, total);
      char percent[16];
      snprintf(percent, sizeof(percent), "%d%%", static_cast<int>((int64_t(page + 1) * 200 + total) / (2 * total)));
      readerchrome::ChromeModel chrome;
      chrome.comic = true;
      chrome.title = title.c_str();
      chrome.chapter = position;
      chrome.pageLabel = percent;
      chrome.permille = pagePermille(page);
      chrome.measure = pageClean;
      chrome.focus = cursorShown_ ? chromeFocus_ : -1;
      readerchrome::drawChrome(renderer, chrome, toolbarUi_->chromeEdges(), toolbarUi_->beginChrome());
      break;
    }
    case Overlay::Jump: {
      if (backdropDirty_) {
        backdropDirty_ = false;
        frostBackdrop();
      }
      // 跳转到 a page: typed on the keys, −/+ one page, the track; "共 214 页" under the number, the tick
      // and 现在 第 12 页 where the reader is.
      char now[40];
      snprintf(now, sizeof(now), tr(STR_COMIC_NOW_FMT), page + 1);
      char pages[40];
      snprintf(pages, sizeof(pages), tr(STR_COMIC_PAGES_FMT), total);
      readerchrome::JumpModel jump;
      jump.title = tr(STR_TOC_JUMP_TITLE);
      jump.pages = total;
      jump.page = jumpPage_;
      jump.currentPermille = pagePermille(page);
      jump.currentLabel = now;
      jump.lands = pages;
      jump.clear = tr(STR_TOC_CLEAR);
      jump.cancel = tr(STR_CANCEL);
      jump.go = tr(STR_TOC_JUMP);
      jump.focusHit = cursor;
      jump.focusIndex = focusIndex_;
      readerchrome::drawJumpCard(renderer, jump, toolbarUi_->beginChrome());
      break;
    }
    case Overlay::More: {
      if (backdropDirty_) {
        backdropDirty_ = false;
        frostBackdrop();
      }
      // 更多: the comic's switches (灰阶显示, 旋转 90°, 从右往左翻页), then 回到第一页.
      using readerchrome::RowKind;
      readerchrome::MoreModel& m = moreModel_;
      m = readerchrome::MoreModel{};
      m.title = tr(STR_TOOL_MORE);
      for (int i = 0; i < moreRowCount_ && m.rowCount < readerchrome::kMoreRows; ++i) {
        readerchrome::MoreRow& row = m.rows[m.rowCount++];
        row.kind = RowKind::Toggle;
        row.group = 0;
        switch (moreRows_[i]) {
          case MoreAction::Tone:
            row.label = tr(STR_COMIC_TONE_GRAY);
            row.on = tone() == comic::Tone::Gray;
            break;
          case MoreAction::Rotate:
            row.label = tr(STR_COMIC_ROTATE);
            row.on = (flags_ & Progress::kRotate) != 0;
            break;
          case MoreAction::Rtl:
            row.label = tr(STR_COMIC_RTL);
            row.on = (flags_ & kRtl) != 0;
            break;
          case MoreAction::FirstPage:
            row.label = tr(STR_COMIC_FIRST_PAGE);
            row.kind = RowKind::Stepper;  // a plain action
            row.group = 1;
            break;
        }
      }
      m.focusHit = cursor;
      m.focusIndex = focusIndex_;
      readerchrome::drawMoreCard(renderer, m, toolbarUi_->beginChrome());
      break;
    }
    default:
      return;
  }
  toolbarUi_->render();  // an empty FreeInkUI screen: touch routing stays open
}

// The open overlay drawn again where it is (a cursor step, a key, a switch): one FAST refresh. The chrome
// repaints its own bands; a card covers the card it replaces.
void ComicReaderActivity::redrawOverlay() {
  RenderLock lock;
  settleOverlayRefresh();
  renderOverlay();
  pushOverlayRefresh();
}

void ComicReaderActivity::handleOverlayInput() {
  if (!toolbarUi_) return;
  const auto routed = toolbarUi_->route(mappedInput);
  if (overlay_ == Overlay::Chrome) {
    handleChromeInput(routed);
    return;
  }
  if (routed.event == ReaderToolbarUi::Event::Chrome) {
    runCardTarget(static_cast<Hit>(routed.value), routed.index, routed.permille);
    return;
  }
  if (routed.routed) return;  // a touch frame the card consumed (or dead space)
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    openOverlay(Overlay::Chrome);  // ‹ / 取消: back to the chrome
    return;
  }
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  if (overlay_ == Overlay::Jump && (left || right) && cursorShown_ && focusHit_ == Hit::JumpTrack) {
    // On the track: a page back / on, the cursor stays.
    jumpPage_ = std::clamp(jumpPage_ + (right ? 1 : -1), 1, std::max(1, pageCount_));
    jumpTyped_ = false;
    redrawOverlay();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (cursorShown_)
      runCardTarget(focusHit_, focusIndex_, -1);
    else
      stepCardFocus(false, false, false, true);
    return;
  }
  stepCardFocus(mappedInput.wasReleased(MappedInputManager::Button::Up),
                mappedInput.wasReleased(MappedInputManager::Button::Down), left, right);
}

void ComicReaderActivity::handleChromeInput(const ReaderToolbarUi::Routed& routed) {
  using Event = ReaderToolbarUi::Event;
  switch (routed.event) {
    case Event::Dismiss:  // the page between the bands
      closeOverlay();
      return;
    case Event::Tool:  // ✕, 跳转 (the 目录 target), ⋯ (the Aa target)
      runChromeButton(routed.value == ReaderToolbarUi::ToolBack       ? 0
                      : routed.value == ReaderToolbarUi::ToolContents ? 2
                                                                      : 3);
      return;
    case Event::Scrub:  // the track: a page along the book
      if (routed.permille >= 0) goToPage(pageAtPermille(routed.permille));
      return;
    default:
      break;
  }
  if (routed.routed) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    closeOverlay();
    return;
  }
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  if (left || right) {
    int slot = 0;
    for (int i = 0; i < kChromeCursorCount; ++i)
      if (kChromeCursor[i] == chromeFocus_) slot = i;
    if (cursorShown_) slot = (slot + (right ? 1 : -1) + kChromeCursorCount) % kChromeCursorCount;
    chromeFocus_ = kChromeCursor[slot];
    cursorShown_ = true;
    redrawOverlay();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) runChromeButton(chromeFocus_);
}

void ComicReaderActivity::runChromeButton(const int focus) {
  chromeFocus_ = focus;
  switch (focus) {
    case 0: {  // ✕: leave the book
      {
        RenderLock lock;
        settleOverlayRefresh();
        dropOverlayState();
        discardOverlayPage();
      }
      leaveBook();
      return;
    }
    case 2:
      openOverlay(Overlay::Jump);
      return;
    case 3:
      openOverlay(Overlay::More);
      return;
    default:
      return;
  }
}

void ComicReaderActivity::jumpKey(const int key) {
  if (key == 10) {
    jumpPage_ = 0;  // 清空
  } else if (key == 11) {
    jumpPage_ /= 10;  // ⌫
  } else if (!jumpTyped_) {
    jumpPage_ = key;  // the first digit replaces the page the card opened on
  } else {
    jumpPage_ = std::min(std::max(1, pageCount_), jumpPage_ * 10 + key);
  }
  jumpTyped_ = key <= 9 || jumpTyped_;
}

void ComicReaderActivity::runCardTarget(const Hit hit, const int index, const int permille) {
  if (hit == Hit::None) return;
  focusHit_ = hit;  // the cursor follows a tap
  focusIndex_ = index;
  switch (hit) {
    // 更多.
    case Hit::MoreClose:  // ✕ / the page above the card
      closeOverlay();
      return;
    case Hit::MoreBack:  // ‹: the chrome
      openOverlay(Overlay::Chrome);
      return;
    case Hit::MoreRow:
      if (index >= 0 && index < moreRowCount_) activateMore(moreRows_[index]);
      return;
    // 跳转到.
    case Hit::JumpKey:
      jumpKey(index);
      redrawOverlay();
      return;
    case Hit::JumpMinus:
    case Hit::JumpPlus:
      jumpPage_ = std::clamp(jumpPage_ + (hit == Hit::JumpPlus ? 1 : -1), 1, std::max(1, pageCount_));
      jumpTyped_ = false;
      redrawOverlay();
      return;
    case Hit::JumpTrack:
      if (permille < 0) return;
      jumpPage_ = pageAtPermille(permille) + 1;
      jumpTyped_ = false;
      redrawOverlay();
      return;
    case Hit::JumpCancel:  // 取消 / the frosted rest: the chrome
      openOverlay(Overlay::Chrome);
      return;
    case Hit::JumpGo:
      goToPage(std::max(1, jumpPage_) - 1);
      return;
    default:
      return;
  }
}

void ComicReaderActivity::activateMore(const MoreAction action) {
  switch (action) {
    case MoreAction::Rtl:  // only the turn direction: the switch flips, the card stays
      flags_ ^= kRtl;
      saveProgress();
      redrawOverlay();
      return;
    case MoreAction::Tone:  // the page decoded again: shown at once
    case MoreAction::Rotate: {
      {
        RenderLock lock;
        settleOverlayRefresh();
        if (action == MoreAction::Tone) {
          flags_ ^= Progress::kMono;
        } else {
          flags_ ^= Progress::kRotate;
          applyOrientation();
        }
        reconfigure();
        forcedRefreshPending = true;
      }
      saveProgress();
      leaveOverlay();
      return;
    }
    case MoreAction::FirstPage:
      goToPage(0);
      return;
  }
}

// The button cursor on a card: Up / Down by rows, Left / Right along the targets (Targets::stepFocus).
bool ComicReaderActivity::stepCardFocus(const bool up, const bool down, const bool left, const bool right) {
  if (!(up || down || left || right) || !toolbarUi_) return false;
  const auto& targets = toolbarUi_->chromeTargets();
  const int current = targets.find(focusHit_, focusIndex_);
  if (!cursorShown_ || current < 0 || targets.t[current].row < 0) {
    // First press on a touch board (or a cursor the card no longer has): show it where it is.
    const int at = current >= 0 && targets.t[current].row >= 0 ? current : targets.stepFocus(-1, 1, false);
    if (at < 0) return false;
    focusHit_ = targets.t[at].hit;
    focusIndex_ = targets.t[at].index;
    cursorShown_ = true;
    redrawOverlay();
    return true;
  }
  const int next = targets.stepFocus(current, (down || right) ? 1 : -1, up || down);
  if (next < 0 || next == current) return true;
  focusHit_ = targets.t[next].hit;
  focusIndex_ = targets.t[next].index;
  redrawOverlay();
  return true;
}

void ComicReaderActivity::onExit() {
  {
    RenderLock lock;
    settleOverlayRefresh();
    dropOverlayState();
    discardOverlayPage();
  }
  if (book_ && (progressDirty_ || isAtEndOfBook())) saveProgress(isAtEndOfBook());
  cache_.end();
  plane_.reset();
  ReaderActivity::onExit();
}

ScreenshotInfo ComicReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  if (privateGrant()) return info;
  snprintf(info.title, sizeof(info.title), "%s", getBookTitle().c_str());
  info.currentPage = std::min(currentPage_ + 1, pageCount_);
  info.totalPages = pageCount_;
  info.progressPercent = pageCount_ > 0 ? info.currentPage * 100 / pageCount_ : 0;
  return info;
}
