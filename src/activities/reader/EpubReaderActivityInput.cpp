#include <BoardConfig.h>
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <esp_system.h>
#include <algorithm>
#include <iterator>
#include <limits>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "EpubReaderUtils.h"
#include "MappedInputManager.h"
#include "ReaderPerf.h"
#include "ReaderUtils.h"
#include "WeReadStreamer.h"
#include "components/ButtonDevice.h"
#include "components/UITheme.h"
#include <bobo/sys.h>
namespace {
// openPanelOnStart(): which book (std::hash of its path) and which panel. 5 bytes.
size_t s_startPanelBook = 0;
EpubReaderActivity::StartPanel s_startPanel = EpubReaderActivity::StartPanel::None;
}  // namespace

void EpubReaderActivity::openPanelOnStart(const std::string& path, const StartPanel panel) {
  s_startPanelBook = std::hash<std::string>{}(path);
  s_startPanel = panel;
}

bool EpubReaderActivity::runStartPanel() {
  if (s_startPanel == StartPanel::None) return false;
  if (s_startPanelBook != std::hash<std::string>{}(bookPath)) {
    s_startPanel = StartPanel::None;  // meant for another book that never opened
    return false;
  }
  // Once the first page is on screen and the framebuffer holds it.
  if (!section || !lastRenderCompleteMs || overlay != Overlay::None || pageBufferStale.load()) return false;
  const StartPanel panel = s_startPanel;
  s_startPanel = StartPanel::None;
  if (panel == StartPanel::Contents && epub->getTocItemsCount() > 0) {
    openOverlay(Overlay::Contents);
    return true;
  }
  if (panel == StartPanel::Bookmarks) {
    tocOpenTab_ = 1;  // 目录's 书签 tab (its add row works on an empty list too)
    openOverlay(Overlay::Contents);
    return true;
  }
  return false;
}

void EpubReaderActivity::loop() {
  if (!epub || grantLoadFailed_.load()) {
    leaveBook(bobo::svc::ReaderOutcome::Failed);
    return;
  }

  trackAaCatchUp();
  rememberBookOnceRendered();
  pollShelfAdd();
  flushProgress(false);
  if (handleMissingChapter()) return;
  if (runStartPanel()) return;
  int pendingTouchX = 0, pendingTouchY = 0;
  const bool hasPendingTouch = mappedInput.wasScreenTapped(pendingTouchX, pendingTouchY);
  if (hasPendingTouch) MappedInputManager::injectTap(pendingTouchX, pendingTouchY);
  if (!hasPendingTouch) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock() &&
        highlights_.update(
            *epub, currentSpineIndex,
            !WeReadStreamer::networkBusy() &&
                bobo::sys::free_heap() > (HalMemory::getPsramHeap().freeBytes > 256 * 1024 ? 64 : 80) * 1024 &&
                bobo::sys::max_alloc_heap() > 16 * 1024 && bobo::time::millis() - lastPageTurnTime > 700))
      requestUpdate();
  }

  // Someone else turned the screen while this reader was stacked (the control
  // center's orientation tile). Reflow before the next render, or the page
  // would be drawn with a layout built for the previous frame size.
  if (appliedOrientation != SETTINGS.orientation) {
    applyOrientation(SETTINGS.orientation);
    requestUpdate();
    return;
  }

  const bool atEndOfBook = currentSpineIndex > 0 && currentSpineIndex >= epub->getSpineItemsCount();

  if (overlay == Overlay::None && !highlights_.bookId().empty()) {
    int x = 0, y = 0;
    if (mappedInput.wasScreenTapped(x, y)) {
      if (const auto* highlight = highlights_.hit(x, y)) {
        openCommunity(highlight);
        return;
      }
      if (communityFooter_[2] > 0 && x >= communityFooter_[0] && x < communityFooter_[0] + communityFooter_[2] &&
          y >= communityFooter_[1] - 6 && y < communityFooter_[1] + communityFooter_[3] + 6) {
        openCommunity();
        return;
      }
      MappedInputManager::injectTap(x, y);
    }
  }

  if (showBookmarkMessage && (bobo::time::millis() - bookmarkMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showBookmarkMessage = false;
    requestUpdate();
  }

  // The toolbar reader menu owns all input while shown, ahead of the automatic page turn
  // below: the More panel's rate popup switches automatic turning on and leaves the panel
  // open, so the timer must neither flip the page under it nor eat the panel's next
  // Confirm/Back release.
  if (overlay != Overlay::None) {
    turnBackpressure_.clear();
    // Hold the interval (and the AA catch-up's settle) at zero elapsed so closing the panel starts a fresh one.
    lastPageTurnTime = bobo::time::millis();
    aaCatchUp_.input(static_cast<uint32_t>(lastPageTurnTime));
    handleOverlayInput();
    return;
  }

  const auto touch =
      ReaderUtils::detectTouchPageTurn(renderer, mappedInput, ReaderUtils::isRtlBookLanguage(epub->getLanguage()));

  switch (mappedInput.homeButtonAction()) {
    case HomeButtonAction::ReaderMenu:
    case HomeButtonAction::Bookmark:
    case HomeButtonAction::Footnotes:
      automaticPageTurnActive = false;
      break;
    default:
      break;
  }

  if (automaticPageTurnActive) {
    turnBackpressure_.clear();
    const bool touchStopsAutoTurn = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
        mappedInput.wasReleased(MappedInputManager::Button::Back) || touchStopsAutoTurn) {
      automaticPageTurnActive = false;
      if (touchStopsAutoTurn) haptic_feedback::touchAction();
      requestUpdate();
      return;
    }

    if (!section) {
      requestUpdate();
      return;
    }

    if (RenderLock::peek()) {
      lastPageTurnTime = bobo::time::millis();
      return;
    }

    if ((bobo::time::millis() - lastPageTurnTime) >= pageTurnDuration) {
      pageTurn(true);
      requestUpdate();
      return;
    }
  }

  const unsigned long confirmHoldMs = confirmLongPressThreshold();
  const bool confirmLongPressed =
      confirmHoldMs != 0 && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, confirmHoldMs);
  const bool confirmReleased = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  if (confirmLongPressed && SETTINGS.longPressMenuFunction == CrossPointSettings::LP_MENU_BOOKMARK) {
    toggleBookmarkWithMessage();
  }

  switch (mappedInput.homeButtonAction()) {
    case HomeButtonAction::Bookmark:
      if (!showBookmarkMessage) toggleBookmarkWithMessage();
      return;
    case HomeButtonAction::ReaderMenu:
      if (section)
        openOverlay(Overlay::Toolbar);
      else
        openReaderMenu();
      return;
    default:
      break;
  }

  // Link taps take priority over the reader-menu and page-turn zones.
  if (!atEndOfBook && !currentPageLinks.empty() && SETTINGS.touchReaderControls && mappedInput.hasTouch()) {
    int touchX = 0;
    int touchY = 0;
    if (mappedInput.wasScreenTapped(touchX, touchY)) {
      const auto* link = EpubReaderUtils::linkAtPoint(currentPageLinks, touchX, touchY, currentPageLinkMarginLeft,
                                                      currentPageLinkMarginTop);
      if (link) {
        navigateToHref(link->href, true);
        haptic_feedback::touchAction();
        return;
      }
    }
  }

  if constexpr (buttonui::kEnabled) {
    // Button boards: front keys act directly (返回 = 书架 via handleBackNavigation,
    // 左 = 目录, 右 = 书签, 确认 = 设置 via Toolbar below). Side keys turn pages.
    if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      turnBackpressure_.clear();
      if (section)
        openOverlay(Overlay::Contents);
      else
        openReaderMenu();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      turnBackpressure_.clear();
      runMoreAction(MoreAction::Bookmarks);
      return;
    }
  }

  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
  if (confirmReleased || touchMenu) {
    if (touchMenu) haptic_feedback::touchAction();
    // The page is on screen and in the framebuffer, so paint the toolbar over
    // it (one refresh).
    if (section) {
      turnBackpressure_.clear();
      openOverlay(Overlay::Toolbar);
    } else {
      openReaderMenu();
    }
  }

  if (footnoteDepth > 0 && mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() < ReaderUtils::GO_BACK_OR_HOME_MS) {
    restoreSavedPosition();
    return;
  }

  if (handleBackNavigation()) {
    return;
  }

  if (mappedInput.homeButtonAction() == HomeButtonAction::Footnotes ||
      (!buttonui::kEnabled && SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FOOTNOTES &&
       mappedInput.wasReleased(MappedInputManager::Button::Power) &&
       !mappedInput.wasReleased(MappedInputManager::Button::Down))) {
    if (footnoteDepth > 0) {
      restoreSavedPosition();
    } else {
      openFootnoteSelect(false);
    }
    return;
  }

  constexpr unsigned long kMinManualTurnGapMs = 200;
  constexpr unsigned long kQuickTurnMs = 1500;  // a turn this soon after the last skips the grays
  const bool turnGuardActive = RenderLock::peek() || (bobo::time::millis() - lastPageTurnTime) < kMinManualTurnGapMs;
  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered && !turnBackpressure_.pending()) {
    if (!catchUpAaWhenIdle() && !prewarmNextWhenIdle()) buildAheadWhenIdle();
    return;
  }
  noteAaInput();

  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) {
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Power) &&
      mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    return;
  }

  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool longPress = !fromTilt && heldMs >= ReaderUtils::SKIP_HOLD_MS;
  if ((prevTriggered || nextTriggered) && longPress && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP) {
    turnBackpressure_.clear();
    const bool succeeded = skipPages(nextTriggered ? 1 : -1);
    if (succeeded && (touch.prev || touch.next)) haptic_feedback::touchAction(true);
    requestUpdate();
    return;
  }

  if ((prevTriggered || nextTriggered) && longPress &&
      SETTINGS.longPressButtonBehavior == SETTINGS.ORIENTATION_CHANGE) {
    turnBackpressure_.clear();
    const uint8_t newOrientation =
        nextTriggered ? (SETTINGS.orientation - 1 + SETTINGS.ORIENTATION_COUNT) % SETTINGS.ORIENTATION_COUNT
                      : (SETTINGS.orientation + 1) % SETTINGS.ORIENTATION_COUNT;
    applyOrientation(newOrientation);
    if (touch.prev || touch.next) haptic_feedback::touchAction(true);
    requestUpdate();
    return;
  }

  if (!section) {
    requestUpdate();
    return;
  }

  if (prevTriggered || nextTriggered) {
    if (turnGuardActive || bobo::time::millis() - lastPageTurnTime < kQuickTurnMs) fastTurnRequested_.store(true);
    if (!readerperf::turnAt) readerperf::turnAt = bobo::time::millis();
    if (turnBackpressure_.enqueue(prevTriggered ? -1 : 1, bobo::time::millis())) {
      slowTurnHintRequested_.store(true);
      LOG_DBG("ERS", "Page turn burst coalesced");
    }
    pendingManualTurnTouch = touch.prev || touch.next;
  }
  if (turnGuardActive) return;
  const int pending = turnBackpressure_.take();
  if (pending == 0) return;
  const bool forward = pending > 0;
  const bool succeeded = pageTurn(forward);
  if (succeeded && pendingManualTurnTouch) haptic_feedback::touchAction();
  pendingManualTurnTouch = false;
  requestUpdate();
}

unsigned long EpubReaderActivity::confirmLongPressThreshold() const {
  return SETTINGS.longPressMenuFunction == CrossPointSettings::LP_MENU_BOOKMARK ? ReaderUtils::BOOKMARK_HOLD_MS : 0;
}

void EpubReaderActivity::toggleAutoPageTurn(const uint8_t selectedPageTurnOption) {
  if (selectedPageTurnOption == 0 || selectedPageTurnOption >= std::size(PAGE_TURN_RATES)) {
    automaticPageTurnActive = false;
    return;
  }

  lastPageTurnTime = bobo::time::millis();
  pageTurnDuration = (1UL * 60 * 1000) / PAGE_TURN_RATES[selectedPageTurnOption];
  automaticPageTurnActive = true;

  const uint8_t statusBarHeight = UITheme::getInstance().getStatusBarHeight();
  if (statusBarHeight == 0 || statusBarHeight == UITheme::getInstance().getProgressBarHeight()) {
    RenderLock lock;
    keepReadingPosition();
    resetSection();
  }
}

bool EpubReaderActivity::pageTurn(bool isForwardTurn) {
  if (!section) return false;
  if (!readerperf::turnAt) readerperf::turnAt = bobo::time::millis();
  {
    RenderLock lock;
    clearDeferredReposition();
  }
  if (isForwardTurn) {
    if (section->currentPage < section->pageCount - 1 || section->isBuilding()) {
      section->currentPage++;
    } else if (currentSpineIndex + 1 < epub->getSpineItemsCount()) {
      RenderLock lock;
      nextPageNumber = 0;
      currentSpineIndex++;
      resetSection();
    } else {
      currentSpineIndex = epub->getSpineItemsCount();
    }
  } else if (section->currentPage > 0) {
    section->currentPage--;
  } else if (currentSpineIndex > 0) {
    RenderLock lock;
    nextPageNumber = 0;
    pendingPageJump = std::numeric_limits<uint16_t>::max();
    currentSpineIndex--;
    resetSection();
  } else {
    return false;
  }
  lastPageTurnTime = bobo::time::millis();
  return true;
}

// The long press: to the next contents entry, or back to the start of the one being read (then the one
// before it).
bool EpubReaderActivity::skipPages(int amount) { return stepChapter(amount > 0 ? 1 : -1, true); }

int EpubReaderActivity::currentTocIndex() const {
  if (!epub) return -1;
  if (!section) return epub->getTocIndexForSpineIndex(currentSpineIndex);
  RenderLock lock;  // the render task lays the chapter out: its anchor list grows meanwhile
  chapterToc_.update(*epub, *section, currentSpineIndex);
  return chapterToc_.entryForPage(section->currentPage);
}

bool EpubReaderActivity::stepChapter(const int direction, const bool toStartFirst) {
  if (!section || !epub) return false;
  RenderLock lock;
  const int current = currentTocIndex();
  int target = -1;
  if (direction > 0) {
    target = chapterToc_.entryAfter(section->currentPage);
    // Past this file's own entries: the first entry of the next file that has any.
    for (int s = currentSpineIndex + 1; target < 0 && s < epub->getSpineItemsCount(); ++s) {
      target = ChapterToc::ownFirstEntry(*epub, s);
    }
  } else if (current >= 0) {
    const int start = chapterToc_.pageOf(current);  // -1: it starts in an earlier file
    const bool atStart = start >= 0 && section->currentPage <= start;
    target = toStartFirst && !atStart ? current : current - 1;
  }
  if (target >= 0 && gotoTocEntry(target)) return true;

  // Nothing in the contents that way (front or back matter outside it): by file, as before.
  clearDeferredReposition();
  if (direction > 0) {
    if (currentSpineIndex + 1 >= epub->getSpineItemsCount()) return false;
    nextPageNumber = 0;
    currentSpineIndex++;
    resetSection();
    return true;
  }
  if (section->currentPage > 0) {
    section->currentPage = 0;
    return true;
  }
  if (currentSpineIndex == 0) return false;
  nextPageNumber = 0;
  currentSpineIndex--;
  resetSection();
  return true;
}

bool EpubReaderActivity::gotoTocEntry(const int tocIndex) {
  if (tocIndex < 0 || tocIndex >= epub->getTocItemsCount()) return false;
  const auto item = epub->getTocItem(tocIndex);
  if (item.spineIndex < 0) return false;
  RenderLock lock;
  clearDeferredReposition();
  if (section && item.spineIndex == currentSpineIndex) {
    // In this file: its page, laid out up to it if need be. The build carries on; nothing restarts.
    std::optional<uint16_t> page =
        item.anchor.empty() ? std::optional<uint16_t>(0) : section->findAnchor(item.anchor);
    bool failed = false;
    while (!page && section->isBuilding()) {
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
        failed = true;
        break;
      }
      page = section->findAnchor(item.anchor);
    }
    if (!failed && page && *page < section->pageCount) {
      section->currentPage = *page;
      return true;
    }
    if (!failed && !section->isBuilding() && !section->isPartial()) return false;  // no such anchor
  }
  currentSpineIndex = chapterSelectionSpine(item.spineIndex);
  pendingAnchor = item.anchor;
  nextPageNumber = 0;
  resetSection();
  return true;
}

void EpubReaderActivity::jumpToPercent(int percent) {
  percent = std::clamp(percent, 0, 100);
  jumpToProgress(static_cast<float>(percent) / 100.0f);
}

void EpubReaderActivity::jumpToProgress(const float fraction) {
  const size_t bookSize = epub->getBookSize();
  if (bookSize == 0) return;

  auto targetSize = static_cast<size_t>(static_cast<double>(std::clamp(fraction, 0.0f, 1.0f)) * bookSize);
  if (targetSize >= bookSize) targetSize = bookSize - 1;

  const int spineCount = epub->getSpineItemsCount();
  if (spineCount == 0) return;

  int targetSpineIndex = spineCount - 1;
  size_t prevCumulative = 0;

  for (int i = 0; i < spineCount; i++) {
    const size_t cumulative = epub->getCumulativeSpineItemSize(i);
    if (targetSize <= cumulative) {
      targetSpineIndex = i;
      prevCumulative = (i > 0) ? epub->getCumulativeSpineItemSize(i - 1) : 0;
      break;
    }
  }

  const size_t cumulative = epub->getCumulativeSpineItemSize(targetSpineIndex);
  const size_t spineSize = (cumulative > prevCumulative) ? (cumulative - prevCumulative) : 0;
  pendingSpineProgress =
      (spineSize == 0) ? 0.0f : static_cast<float>(targetSize - prevCumulative) / static_cast<float>(spineSize);
  pendingSpineProgress = std::clamp(pendingSpineProgress, 0.0f, 1.0f);

  {
    RenderLock lock;
    clearDeferredReposition();
    if (section && targetSpineIndex == currentSpineIndex && section->layoutReachedFraction(pendingSpineProgress)) {
      // Within the chapter on screen, laid out that far: just the page.
      section->currentPage = section->pageAtFraction(pendingSpineProgress);
    } else {
      currentSpineIndex = targetSpineIndex;
      nextPageNumber = 0;
      pendingPercentJump = true;
      resetSection();
    }
  }
  requestUpdate();
}

void EpubReaderActivity::navigateToHref(const std::string& hrefStr, const bool savePosition) {
  std::string anchor;
  const auto hashPos = hrefStr.find('#');
  if (hashPos != std::string::npos && hashPos + 1 < hrefStr.size()) {
    anchor = hrefStr.substr(hashPos + 1);
  }

  const bool sameFile = !hrefStr.empty() && hrefStr[0] == '#';
  const int targetSpineIndex = sameFile ? currentSpineIndex : epub->resolveHrefToSpineIndex(hrefStr);

  if (targetSpineIndex < 0) {
    LOG_DBG("ERS", "Could not resolve href: %s", hrefStr.c_str());
    return;
  }

  if (savePosition) {
    // Full: drop the oldest entry so Back always returns from the newest jump.
    if (footnoteDepth == MAX_FOOTNOTE_DEPTH) {
      std::copy(savedPositions + 1, savedPositions + MAX_FOOTNOTE_DEPTH, savedPositions);
      footnoteDepth--;
    }
    // A child screen (menu, footnote list) may have released the section;
    // nextPageNumber then holds the page it was on.
    const int page = section ? section->currentPage : nextPageNumber;
    savedPositions[footnoteDepth] = {currentSpineIndex, page};
    footnoteDepth++;
    LOG_DBG("ERS", "Saved position [%d]: spine %d, page %d", footnoteDepth, currentSpineIndex, page);
  }

  {
    RenderLock lock;
    clearDeferredReposition();
    pendingAnchor = std::move(anchor);
    currentSpineIndex = targetSpineIndex;
    nextPageNumber = 0;
    resetSection();
  }
  requestUpdate();
  LOG_DBG("ERS", "Navigated to spine %d for href: %s", targetSpineIndex, hrefStr.c_str());
}

void EpubReaderActivity::saveLinkStack() const {
  // [depth] then depth x (spine u16 LE, page u16 LE)
  uint8_t data[1 + MAX_FOOTNOTE_DEPTH * 4];
  size_t size = 0;
  data[size++] = static_cast<uint8_t>(footnoteDepth);
  for (int i = 0; i < footnoteDepth; i++) {
    const SavedPosition& pos = savedPositions[i];
    data[size++] = pos.spineIndex & 0xFF;
    data[size++] = (pos.spineIndex >> 8) & 0xFF;
    data[size++] = pos.pageNumber & 0xFF;
    data[size++] = (pos.pageNumber >> 8) & 0xFF;
  }
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("ERS", epub->getCachePath() + "/links.bin", f)) return;
  if (f.write(data, size) != size) LOG_ERR("ERS", "Failed to write link stack");
}

void EpubReaderActivity::loadLinkStack() {
  const std::string path = epub->getCachePath() + "/links.bin";
  if (!bobo::storage::exists(path.c_str())) return;
  {
    bobo::storage::File f;
    uint8_t data[1 + MAX_FOOTNOTE_DEPTH * 4];
    if (bobo::storage::openFileForRead("ERS", path, f)) {
      const int size = f.read(data, sizeof(data));
      const int depth = size > 0 ? data[0] : 0;
      if (depth >= 1 && depth <= MAX_FOOTNOTE_DEPTH && size == 1 + depth * 4) {
        const int spineCount = epub->getSpineItemsCount();
        bool valid = true;
        for (int i = 0; i < depth; i++) {
          const uint8_t* p = data + 1 + i * 4;
          savedPositions[i] = {p[0] | (p[1] << 8), p[2] | (p[3] << 8)};
          valid = valid && savedPositions[i].spineIndex < spineCount;
        }
        if (valid) {
          footnoteDepth = depth;
          LOG_DBG("ERS", "Loaded link stack, depth %d", depth);
        }
      }
    }
  }
  // Consumed once: a later exit rewrites it, and an unclean shutdown must not
  // resurrect a stale stack.
  bobo::storage::remove(path.c_str());
}

void EpubReaderActivity::restoreSavedPosition() {
  if (footnoteDepth <= 0) return;
  footnoteDepth--;
  const auto& pos = savedPositions[footnoteDepth];
  LOG_DBG("ERS", "Restoring position [%d]: spine %d, page %d", footnoteDepth, pos.spineIndex, pos.pageNumber);

  {
    RenderLock lock;
    clearDeferredReposition();
    currentSpineIndex = pos.spineIndex;
    nextPageNumber = pos.pageNumber;
    resetSection();
  }
  requestUpdate();
}
