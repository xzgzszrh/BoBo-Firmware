#include "ReaderActivity.h"
#include "reading/WeReadBookPath.h"
#include <bobo/time.h>
#include <BoardConfig.h>
#include <ComicBook.h>
#include <FontCacheManager.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "ComicReaderActivity.h"
#include "CrossPointState.h"
#include "EpubReaderActivity.h"
#include <bobo/net.h>
#include "ReaderPerf.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "planner/TodayFocus.h"
#include "reading/ReadingStats.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <bobo/sys.h>
ReaderActivity::ReaderActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                               std::string bookPath, const bool allowFastInitialRefresh)
    : Activity(name, renderer, mappedInput), bookPath(std::move(bookPath)) {
  const bool fastFirstPage = allowFastInitialRefresh;
  if (fastFirstPage) {
    const int refreshFrequency = SETTINGS.getRefreshFrequency();
    pagesUntilFullRefresh = refreshFrequency > 1 ? refreshFrequency : 2;
  }
}

std::unique_ptr<ReaderActivity> ReaderActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                       std::string path, const bool allowFastInitialRefresh) {
  if (!reading::bookPathAvailable(path)) return nullptr;
  // A .cbz or an image folder: the comic reader (lib/Comic).
  if (comic::isComicPath(path)) {
    auto comicReader =
        makeUniqueNoThrow<ComicReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
    if (!comicReader) LOG_ERR("READER", "OOM: comic reader activity");
    return comicReader;
  }
  auto activity =
      makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  if (!activity) LOG_ERR("READER", "OOM: reader activity");
  return activity;
}

ReaderActivity::~ReaderActivity() {
  // A higher-priority navigation can destroy the pending activity before onEnter/onExit.
  if (borrowed() && !activityManager.sleeping())
    bobo::svc::systemReader().finish(grant_, bobo::svc::ReaderOutcome::Cancelled, -1, false);
  // The book's font (使用出版方字体) and the popup callback that points here go with the book.
  RenderLock lock;
  sdFontSystem.closeBook(this, renderer);
}

void ReaderActivity::applyInitialOrientation() { ReaderUtils::applyOrientation(renderer, SETTINGS.orientation); }

LockScreen ReaderActivity::lockScreen() const {
  // Do not park a private page on glass or in the global Quick Resume frame file.
  return borrowed() ? LockScreen::custom([](const GfxRenderer& r) { r.clearScreen(); }) : Activity::lockScreen();
}

void ReaderActivity::disableFastInitialRefresh() { pagesUntilFullRefresh = 0; }

void ReaderActivity::onEnter() {
  Activity::onEnter();

  // Heap ledger for field crash reports: free vs largest block distinguishes a
  // leak (free falls) from fragmentation (free stable, largest collapses).
  LOG_INF("MEM", "reader enter: free=%u max_block=%u", (unsigned)bobo::sys::free_heap(), (unsigned)bobo::sys::max_alloc_heap());

  if (borrowed() && bobo::svc::systemReader().beforeLoad(grant_, bookPath, source_) != bobo::svc::Result::Ok) {
    leaveBook(bobo::svc::ReaderOutcome::Failed);
    return;
  }
  if (!bobo::storage::exists(bookPath.c_str())) {
    LOG_ERR("READER", "File does not exist");
    leaveBook(bobo::svc::ReaderOutcome::Failed);
    return;
  }

  // Clear remembered book after opening it
  if (!borrowed() && !APP_STATE.openEpubPath.empty()) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }

  const uint32_t enteredAt = bobo::time::millis();
  LOG_INF("PERF", "open enter +%lums", static_cast<unsigned long>(readerperf::since(readerperf::openAt)));
  // 使用出版方字体: with the setting on, the book's own font becomes the reader face. Taken out of the
  // book once (a popup while it is written to the card), then read from the book's cache.
  sdFontSystem.openBook(this, bookPath, [this] {
    RenderLock lock;
    GUI.drawPopup(renderer, tr(STR_PUBLISHER_FONT_PREPARING));
  });
  sdFontSystem.ensureLoaded(renderer);
  const uint32_t fontAt = bobo::time::millis();
  applyInitialOrientation();

  if (!loadBook()) {
    leaveBook(bobo::svc::ReaderOutcome::Failed);
    return;
  }
  // A book opened for the first time has its spine only now: its font is looked at here.
  sdFontSystem.ensureLoaded(renderer);
  // 阅读统计: the time this book's text is on screen from here on.
  if (!borrowed()) {
    statsKey_ = statsBookKey();
    readingstats::openBook(statsKey_.c_str(), getBookTitle().c_str());
  }
  LOG_INF("PERF", "open font=%lums book=%lums", static_cast<unsigned long>(fontAt - enteredAt),
          static_cast<unsigned long>(bobo::time::millis() - fontAt));

  requestUpdate();
}

void ReaderActivity::rememberBookOnceRendered() {
  if (borrowed() || bookRemembered || !pageRendered.load(std::memory_order_acquire)) return;
  bookRemembered = true;
  APP_STATE.openEpubPath = bookPath;
  APP_STATE.saveToFile();
  RECENT_BOOKS.addBook(bookPath, getBookTitle(), getBookAuthor(), getBookThumbBmpPath());
}

void ReaderActivity::onExit() {
  if (borrowed()) {
    auto& nav = bobo::svc::systemReader();
    const int percent = firstPageShown() ? grantPercent() : -1;
    if (activityManager.sleeping() && !grantLoadFailed_.load()) nav.notePosition(grant_, percent);
    else nav.finish(grant_, grantLoadFailed_.load() ? bobo::svc::ReaderOutcome::Failed : bobo::svc::ReaderOutcome::Cancelled,
                    percent, false);  // Home/replacement isn't the end of the book.
  }
  bobo::net::readerDone();  // reader-first: the closing sync and Home's jobs need not wait
  Activity::onExit();
  {
    // The book's font files close: its cache may be deleted from the library next.
    RenderLock lock;
    sdFontSystem.closeBook(this, renderer);
  }

  // upstream 9ac34757 (#4533): the first page can finish rendering after the last reader loop.
  rememberBookOnceRendered();

  // Retain bounded glyph/face caches on PSRAM boards with healthy headroom, so the
  // next open redraws from them; low-memory devices still release them before the
  // next screen allocates. The vector arenas live in PSRAM, so the internal heap's
  // largest block (fragmented by Wi-Fi/TLS) is no reason to drop them.
  const auto internal = HalMemory::getInternalHeap();
  const bool retainFonts = HalMemory::getPsramHeap().freeBytes > 512 * 1024 && internal.freeBytes > 80 * 1024;
  if (!retainFonts) {
    if (auto* fontCache = renderer.getFontCacheManager()) fontCache->releaseSdFontCaches();
#if defined(BOBO_LITE) && BOBO_LITE
    // BoBoLite (no PSRAM): the reader's FreeType faces and glyph caches are internal RAM the next
    // screen's UI fonts need; the next book open loads them again (ensureLoaded).
    RenderLock lock;
    sdFontSystem.releaseReaderFont(renderer);
#endif
  }

  LOG_INF("MEM", "reader exit: free=%u max_block=%u", (unsigned)bobo::sys::free_heap(), (unsigned)bobo::sys::max_alloc_heap());

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  APP_STATE.readerActivityLoadCount = 0;
  if (!statsKey_.empty()) readingstats::closeBook(statsKey_.c_str());
  if (!borrowed()) todayfocus::noteReadingEnded();
  APP_STATE.saveToFile();
}

// Leaving a book returns to the screen it was opened from. The system home
// stays a long Back or the home gesture away.
void ReaderActivity::leaveBook(bobo::svc::ReaderOutcome outcome) {
  if (!borrowed()) {
    activityManager.leaveReader();
    return;
  }
  {
    RenderLock lock(*this);
    const int percent = outcome == bobo::svc::ReaderOutcome::Completed ? 100 : firstPageShown() ? grantPercent() : -1;
    bobo::svc::systemReader().finish(grant_, outcome, percent, true);
  }
  activityManager.goHome();  // Safe landing; the host resumes the original logical session on its next dispatch.
}

bool ReaderActivity::handleBackNavigation() {
  return ReaderUtils::handleBackNavigation(mappedInput, activityManager,
                                           {this, [](void* ctx) { static_cast<ReaderActivity*>(ctx)->leaveBook(); }});
}

bool ReaderActivity::handleEndOfBookPageTurn(const bool prevTriggered, const bool nextTriggered) {
  if (!isAtEndOfBook()) return false;
  if (nextTriggered) {
    leaveBook(bobo::svc::ReaderOutcome::Completed);
  } else if (prevTriggered) {
    onReturnFromEndOfBook();
    requestUpdate();
  }
  return true;
}

void ReaderActivity::render(RenderLock&&) {
  if (isAtEndOfBook()) {
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, renderer.getScreenHeight() * 3 / 8, tr(STR_END_OF_BOOK), true,
                              EpdFontFamily::BOLD);
    renderer.displayBuffer();
    onEndOfBookRendered();
    markPageRendered();
    return;
  }
  renderBook();
}

bool ReaderActivity::handleForcedRefresh() {
  {
    RenderLock lock(*this);
    pagesUntilFullRefresh = 1;
    forcedRefreshPending = true;
  }
  requestUpdate();
  return true;
}
