#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <I18n.h>
#include <bobo/log.h>
#include <Utf8.h>
#include <WeReadStore.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "MappedInputManager.h"
#include "ReaderChromeUi.h"
#include "WeReadStreamer.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadShelfActivity.h"
#include "apps/WeReadInstall.h"
#include "components/Frost.h"
#include "components/UiDensity.h"
#include "reading/KOReaderEntry.h"

// The reader menu's plumbing: the toolbar, opening / closing / repainting an overlay card over the page
// (frosted for 目录, 更多 and 主题与设置), the button cursor shared by the cards, and the 更多 card.
// 主题与设置 / 自定义: EpubReaderActivityTheme.cpp; 目录: EpubReaderActivityContents.cpp.

namespace {
// Panels that run the grayscale anti-aliasing pass: closing re-renders the page so the AA planes come back.
bool xteinkClassPanel() { return display.grayscaleCapabilities().supported(); }

// Confirm held this long is a long press (the button boards' hold on a tile or a row).
constexpr unsigned long kConfirmHoldMs = 700;

constexpr StrId kOrientIds[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_ORIENTATION_INVERTED,
                                StrId::STR_LANDSCAPE_CCW};
static_assert(std::size(kOrientIds) == CrossPointSettings::ORIENTATION_COUNT, "orientation labels");
}  // namespace

std::string EpubReaderActivity::currentChapterTitle() const {
  if (!highlights_.bookId().empty() && !highlights_.chapterTitle().empty()) return highlights_.chapterTitle();
  if (!epub) return "";
  const int tocIndex = currentTocIndex();
  if (tocIndex != -1) {
    return epub->getTocItem(tocIndex).title;
  }
  return tr(STR_UNNAMED);
}

void EpubReaderActivity::discardOverlayPage() {
  if (!overlayPageStored) return;
  renderer.discardStoredBwBuffer();
  overlayPageStored = false;
}

// Push freshly painted overlay chrome: FAST, or HALF when the whole backdrop changed (a frosted page
// coming or going). Where the panel supports it the refresh runs deferred, so the loop keeps polling input
// while the waveform runs. Caller must hold the RenderLock.
void EpubReaderActivity::pushOverlayRefresh() {
  const auto mode = overlayHalf_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
  overlayHalf_ = false;
  if (renderer.supportsAsyncRefresh()) {
    renderer.displayBufferAsync(mode);
    overlayRefreshPending = true;
  } else {
    renderer.displayBuffer(mode);
  }
}

// Wait out a pending deferred overlay refresh and reseed the panel's differential baseline from the
// framebuffer (the async path skips the post-refresh resync). Caller must hold the RenderLock.
void EpubReaderActivity::settleOverlayRefresh() {
  if (!overlayRefreshPending) return;
  overlayRefreshPending = false;
  renderer.cleanupGrayscaleWithFrameBuffer();  // waits, then reseeds the baseline
}

bool EpubReaderActivity::frostBackdrop() {
  if (!SETTINGS.frostedPopups) return false;
  if (!ui::frost::frostScreen(renderer)) return false;
  // The same page frosted again (one frosted card for another, a popup gone) is the frost the glass already
  // shows: FAST. Frost coming over a clear page: HALF.
  if (!frostShown_) overlayHalf_ = true;
  frostShown_ = true;
  return true;
}

bool EpubReaderActivity::confirmHeld() const { return mappedInput.getHeldTime() >= kConfirmHoldMs; }

void EpubReaderActivity::repaintOverlayFromPage() {
  RenderLock lock;
  settleOverlayRefresh();
  if (overlayPageStored) {
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    overlayPageStored = renderer.storeBwBuffer();  // a clean page: measure the bands again
    bandsDirty_ = true;
    backdropDirty_ = true;
    if (frostShown_ && !frostedCard()) {
      frostShown_ = false;
      overlayHalf_ = true;  // the dots go
    }
    renderOverlay();
    pushOverlayRefresh();
    return;
  }
  requestUpdate();
}

void EpubReaderActivity::openOverlay(Overlay target) {
  mappedInput.resetHomeButtonInput();
  // Leaving the sheet (主题与设置 / 自定义) for another overlay applies it: the page is then laid out anew.
  const bool relaid = editsTextDraft(overlay) && !editsTextDraft(target) && commitTextDraft();
  if (editsTextDraft(overlay) && !editsTextDraft(target)) releasePreviewFont();
  const Overlay previous = overlay;
  overlay = target;
  if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
  if (previous == Overlay::None) {
    toolbarUi->begin();
    refreshToolbarBookState();
  }
  // Buttons show a cursor from the start; touch boards only once a button moves it.
  panelCursorShown = !mappedInput.hasTouch();
  themeFocusHit_ = readerchrome::Hit::None;
  themeFocusIndex_ = 0;
  switch (target) {
    case Overlay::Toolbar:
      focusedTool = ReaderToolbarUi::ToolContents;  // the chrome's button cursor starts on 目录
      break;
    case Overlay::Contents:
      openContents();
      break;
    case Overlay::Text:
      if (!editsTextDraft(previous)) beginTextDraft();
      themeFocusHit_ = readerchrome::Hit::Preset;
      themeFocusIndex_ = textDraft_.theme;
      break;
    case Overlay::Custom:
      themeFocusHit_ = readerchrome::Hit::CustomTab;
      themeFocusIndex_ = customTab_;
      break;
    case Overlay::More:
      buildMoreActions();
      themeFocusHit_ = readerchrome::Hit::MoreTile;
      break;
    default:
      break;
  }
  panelHoldJumped = false;

  // The page is on screen and in the framebuffer: paint the card straight onto it (from the stored clean
  // page when one overlay replaces another) and push one refresh.
  if (!relaid && section && !pageBufferStale && (previous == Overlay::None || overlayPageStored)) {
    RenderLock lock;
    settleOverlayRefresh();
    if (previous == Overlay::None) {
      overlayPageStored = renderer.storeBwBuffer();  // a clean page: measure the bands again
    } else if (overlayPageStored) {
      // No baseline resync: the glass still shows the old card, the differential must erase it.
      renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
      overlayPageStored = renderer.storeBwBuffer();
    }
    bandsDirty_ = true;
    backdropDirty_ = true;
    if (frostShown_ && !frostedCard()) {
      frostShown_ = false;
      overlayHalf_ = true;
    }
    renderOverlay();
    pushOverlayRefresh();
  } else {
    requestUpdate();  // no page in the framebuffer: renderBook() draws the overlay once it is
  }
}

// Close the overlay back to the reading page: the stored page restored and pushed (HALF after a frosted
// card or a previewed sheet: the glass changed all over); Xteink boards re-render for their AA planes.
void EpubReaderActivity::closeOverlayToPage() {
  mappedInput.resetHomeButtonInput();
  const bool relaid = editsTextDraft(overlay) && commitTextDraft();
  releasePreviewFont();
  overlay = Overlay::None;
  tocLayer_ = TocLayer::List;
  overlayPopup.dismiss();  // an option picker cannot outlive its panel
  toolbarUi.reset();       // ~1 KB of interaction table + props, only needed while open
  const bool half = frostShown_ || previewShown_;
  frostShown_ = false;
  previewShown_ = false;
  if (!relaid && !xteinkClassPanel() && overlayPageStored) {
    RenderLock lock;
    settleOverlayRefresh();
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    overlayPageStored = false;
    renderer.displayBuffer(half ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    return;
  }
  discardOverlayPage();
  requestUpdate();  // redraw the clean page
}

void EpubReaderActivity::renderOverlay() {
  if (!epub || !section || !toolbarUi) return;
  // Band and sheet edges end in the gaps between text lines: measured on the clean page only.
  const bool pageClean = bandsDirty_;
  bandsDirty_ = false;

  switch (overlay) {
    case Overlay::Toolbar: {
      // ✕ / title / 书签 on top, 目录 / the track / Aa below; "19 / 42 · 35%" = this chapter's page / its
      // pages · the book.
      const int pageCount = section->estimatedTotalPages();
      const float chapterProgress =
          pageCount > 0 ? static_cast<float>(section->currentPage + 1) / static_cast<float>(pageCount) : 0.0f;
      const float bookProgress = epub->calculateProgress(currentSpineIndex, chapterProgress);
      char pageLabel[40];
      snprintf(pageLabel, sizeof(pageLabel), "%d / %d · %d%%", section->currentPage + 1, std::max(1, pageCount),
               std::clamp(static_cast<int>(bookProgress * 100.0f + 0.5f), 0, 100));
      const std::string bookTitle = getBookTitle();
      const std::string chapter = currentChapterTitle();
      readerchrome::ChromeModel chrome;
      chrome.title = bookTitle.c_str();
      chrome.chapter = chapter.c_str();
      chrome.pageLabel = pageLabel;
      chrome.permille = static_cast<int>(bookProgress * 1000.0f + 0.5f);
      chrome.bookmarked = currentPageBookmarked;
      chrome.measure = pageClean;
      chrome.focus = panelCursorShown ? ReaderToolbarUi::chromeFocus(focusedTool) : -1;
      readerchrome::drawChrome(renderer, chrome, toolbarUi->chromeEdges(), toolbarUi->beginChrome());
      break;
    }
    case Overlay::Text:
      renderThemeSheet(pageClean);
      break;
    case Overlay::Custom:
      renderCustomSheet(pageClean);
      break;
    case Overlay::Contents:
      renderContentsCard();
      break;
    case Overlay::More:
      if (backdropDirty_) {
        backdropDirty_ = false;
        frostBackdrop();
      }
      buildMoreModel();
      moreModel_.focusHit = panelCursorShown ? themeFocusHit_ : readerchrome::Hit::None;
      moreModel_.focusIndex = themeFocusIndex_;
      readerchrome::drawMoreCard(renderer, moreModel_, toolbarUi->beginChrome());
      break;
    default:
      return;
  }
  toolbarUi->render();  // an empty FreeInkUI screen: touch routing stays open
}

void EpubReaderActivity::redrawOverlay() {
  RenderLock lock;  // the render task shares the framebuffer
  settleOverlayRefresh();
  renderOverlay();
  pushOverlayRefresh();
}

bool EpubReaderActivity::stepCardFocus(const bool up, const bool down, const bool left, const bool right) {
  if (!(up || down || left || right)) return false;
  const auto& targets = toolbarUi->chromeTargets();
  const int current = targets.find(themeFocusHit_, themeFocusIndex_);
  if (!panelCursorShown || current < 0 || targets.t[current].row < 0) {
    // First press on a touch board (or a cursor its card no longer has): show it where it is.
    const int at = current >= 0 && targets.t[current].row >= 0 ? current : targets.stepFocus(-1, 1, false);
    if (at < 0) return false;
    themeFocusHit_ = targets.t[at].hit;
    themeFocusIndex_ = targets.t[at].index;
    panelCursorShown = true;
    redrawOverlay();
    return true;
  }
  const int next = targets.stepFocus(current, (down || right) ? 1 : -1, up || down);
  if (next < 0 || next == current) return true;
  themeFocusHit_ = targets.t[next].hit;
  themeFocusIndex_ = targets.t[next].index;
  redrawOverlay();
  return true;
}

void EpubReaderActivity::handleOverlayInput() {
  if (!toolbarUi) return;
  // 更多字体 from 自定义's font list: opened once the list has closed.
  if (fontLibraryRequested_ && !overlayPopup.isActive()) {
    fontLibraryRequested_ = false;
    openFontLibrary();
    return;
  }

  // A modal option picker over the card owns all input while open.
  if (overlayPopup.isActive()) {
    overlayPopup.handleInput(mappedInput, [this] {
      if (overlayPopup.isActive()) {
        paintOverlayPopup();  // highlight moved
        return;
      }
      // Dismissed or selected: the card again over the clean page (the dialog can overhang it).
      repaintOverlayFromPage();
    });
    return;
  }
  const auto fastRedraw = [this] {
    RenderLock lock;
    settleOverlayRefresh();
    renderOverlay();
    pushOverlayRefresh();
  };
  const auto routed = toolbarUi->route(mappedInput);

  switch (overlay) {
    case Overlay::Text:
      handleThemeInput(routed);
      return;
    case Overlay::Custom:
      handleCustomInput(routed);
      return;
    case Overlay::Contents:
      handleContentsInput(routed);
      return;
    case Overlay::More:
      handleMoreInput(routed);
      return;
    default:
      break;
  }

  // --- Toolbar ---
  switch (routed.event) {
    case ReaderToolbarUi::Event::Dismiss:
      closeOverlayToPage();
      return;
    case ReaderToolbarUi::Event::Tool:
      runToolbarTool(routed.value);
      return;
    case ReaderToolbarUi::Event::Top:
      runToolbarTop(routed.value);
      return;
    case ReaderToolbarUi::Event::Scrub:
      jumpToProgress(static_cast<float>(routed.permille) / 1000.0f);
      return;
    default:
      break;
  }
  if (routed.routed) return;  // a touch frame the chrome consumed (or dead space)
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    closeOverlayToPage();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Left) ||
      mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    focusedTool = ReaderToolbarUi::stepTool(focusedTool,
                                            mappedInput.wasReleased(MappedInputManager::Button::Right) ? 1 : -1);
    panelCursorShown = true;
    fastRedraw();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    runToolbarTool(focusedTool);
    return;
  }
  const bool prev = mappedInput.wasReleased(MappedInputManager::Button::Up);
  const bool next = mappedInput.wasReleased(MappedInputManager::Button::Down);
  if (prev || next) {
    stepChapter(next ? 1 : -1, false);
    requestUpdate();
  }
}

// The chrome's buttons: 目录, Aa (主题与设置), 书签; ✕ leaves the book.
void EpubReaderActivity::runToolbarTool(const int tool) {
  switch (tool) {
    case ReaderToolbarUi::ToolBookmark:
      runToolbarTop(ReaderToolbarUi::TopBookmark);
      return;
    case ReaderToolbarUi::ToolContents:
      focusedTool = tool;
      openOverlay(Overlay::Contents);
      return;
    case ReaderToolbarUi::ToolText:
      focusedTool = tool;
      openOverlay(Overlay::Text);
      return;
    case ReaderToolbarUi::ToolMore:
      openOverlay(Overlay::More);
      return;
    case ReaderToolbarUi::ToolNotes:
      // 目录's 笔记 (BoBo阅读's book page asks for it): the card on its tab.
      openOverlay(Overlay::Contents);
      return;
    case ReaderToolbarUi::ToolBack: {
      RenderLock lock;
      settleOverlayRefresh();
    }
      overlay = Overlay::None;
      overlayPopup.dismiss();
      discardOverlayPage();
      leaveBook();
      return;
    default:
      return;
  }
}

void EpubReaderActivity::refreshToolbarBookState() {
  const std::string& id = highlights_.bookId();
  if (id.empty()) {
    toolbarCacheState_ = -1;
    toolbarOnShelf_ = false;
    return;
  }
  toolbarCacheState_ = WeReadStore::isBookComplete(id.c_str())        ? 2
                       : WeReadStreamer::wholeBookPlanned(id.c_str()) ? 1
                                                                      : 0;
  toolbarOnShelf_ = WeReadStore::isBookOnShelf(id.c_str());
}

void EpubReaderActivity::pollShelfAdd() {
  if (!shelfAddGeneration_) return;
  if (!weread::installed()) {
    shelfAddGeneration_ = 0;
    return;
  }
  auto& worker = WeReadBackground::instance();
  if (worker.generation() == shelfAddGeneration_ && (worker.busy() || !worker.ready())) return;
  const bool ok = worker.generation() == shelfAddGeneration_ && worker.takeResult();
  shelfAddGeneration_ = 0;
  if (ok) {
    WeReadStore::ShelfRecord record;
    snprintf(record.bookId, sizeof(record.bookId), "%s", highlights_.bookId().c_str());
    utf8CopyTruncated(record.title, sizeof(record.title), getBookTitle().c_str());
    utf8CopyTruncated(record.author, sizeof(record.author), getBookAuthor().c_str());
    WeReadStore::addBookToShelf(record);
    WeReadShelfActivity::markDirty();
  }
  toolbarOnShelf_ = ok;
  LOG_INF("ERS", "Add to shelf from the reader: %s", ok ? "ok" : "failed");
  if (overlay == Overlay::More) requestUpdate();
}

// 书签 for this page, and for a 微信读书 book its state switches (the marks, caching the whole book, the
// shelf), each a small popup over the card.
void EpubReaderActivity::runToolbarTop(const int button) {
  const char* onOff[] = {tr(STR_WRUI_ON), tr(STR_WRUI_OFF)};
  const char* ok[] = {tr(STR_WRUI_GOT_IT)};
  const std::string id = highlights_.bookId();
  switch (button) {
    case ReaderToolbarUi::TopBookmark:
      // The chrome's 书签 button: one tap marks or unmarks this page (its glyph shows which).
      addBookmark();  // toggles
      discardOverlayPage();
      requestUpdate();
      return;
    case ReaderToolbarUi::TopMarks:
      if (id.empty()) return;
      overlayPopup.show(tr(STR_WRUI_MARKS), onOff, 2, highlights_.enabled() ? 0 : 1, [this](int idx) {
        if ((idx == 0) == highlights_.enabled()) return;
        highlights_.setEnabled(idx == 0);
        discardOverlayPage();
        requestUpdate();
      });
      break;
    case ReaderToolbarUi::TopCache: {
      if (id.empty()) return;
      if (toolbarCacheState_ >= 2) {
        overlayPopup.showMessage(tr(STR_WRUI_CACHE_TITLE), tr(STR_WRUI_CACHE_DONE), ok, 1, 0, [](int) {});
        break;
      }
      const uint32_t total = static_cast<uint32_t>(epub->getSpineItemsCount());
      uint32_t cached = 0;
      for (uint32_t i = 0; i < total; ++i) cached += WeReadStore::isPrivateChapterDownloaded(id.c_str(), i) ? 1 : 0;
      char status[160];
      snprintf(status, sizeof(status), tr(STR_WRUI_CACHE_FMT), static_cast<unsigned>(cached),
               static_cast<unsigned>(total));
      overlayPopup.show(tr(STR_WRUI_CACHE_TITLE), status, onOff, 2, toolbarCacheState_ == 1 ? 0 : 1,
                        [this, id](int idx) {
                          if (idx == 0)
                            WeReadStreamer::requestWholeBook(id.c_str());
                          else
                            WeReadStreamer::cancelWholeBook(id.c_str());
                          refreshToolbarBookState();
                        });
      break;
    }
    case ReaderToolbarUi::TopShelf: {
      if (id.empty()) return;
      if (toolbarOnShelf_) {
        overlayPopup.showMessage(tr(STR_WRUI_SHELF), tr(STR_WRUI_SHELF_ON_HINT), ok, 1, 0, [](int) {});
        break;
      }
      const char* add[] = {tr(STR_WEREAD_SEARCH_ADD_TO_SHELF), tr(STR_WRUI_NOT_NOW)};
      overlayPopup.show(tr(STR_WRUI_SHELF), tr(STR_WRUI_NOT_ON_SHELF), add, 2, 1, [this, id](int idx) {
        if (idx != 0 || shelfAddGeneration_) return;
        auto& worker = WeReadBackground::instance();
        if (!worker.start(WeReadBackground::Job::AddToShelf, id, 0, nullptr, /*offlineApproved=*/true)) return;
        shelfAddGeneration_ = worker.generation();
        toolbarOnShelf_ = true;  // shown at once; pollShelfAdd() corrects a failure
      });
      break;
    }
    default:
      return;
  }
  paintOverlayPopup();
}

// First paint of the option picker over the card (and highlight repaints). The dialog draws over the
// current framebuffer without clearing; erasing it is the popup gate's repaint in handleOverlayInput().
void EpubReaderActivity::paintOverlayPopup() {
  RenderLock lock;
  settleOverlayRefresh();
  overlayPopup.render(renderer);
  pushOverlayRefresh();
}

void EpubReaderActivity::showOrientationPopup() {
  overlayPopup.show(StrId::STR_ORIENTATION, kOrientIds, static_cast<int>(std::size(kOrientIds)),
                    SETTINGS.orientation % CrossPointSettings::ORIENTATION_COUNT, [this](int idx) {
                      if (idx == SETTINGS.orientation) return;
                      applyOrientation(static_cast<uint8_t>(idx));
                      // The stored page is laid out for the old orientation.
                      discardOverlayPage();
                      requestUpdate();
                    });
  paintOverlayPopup();
}

// --- 更多 ----------------------------------------------------------------------------------------
// Four square tiles (旋转, 自动翻页, 截图, 二维码), then grouped rows: a 微信读书 book's own state, the
// switches, where to go, leaving. 目录 / 书签与笔记 / 跳转 live in the 目录 card, 主题 is the sheet below.

void EpubReaderActivity::buildMoreActions() {
  moreItems.clear();
  moreItems.reserve(14);
  const bool weread = !highlights_.bookId().empty() && weread::installed();
  if (weread) {
    moreItems.push_back({MoreAction::Marks, StrId::STR_WRUI_MARKS});
    moreItems.push_back({MoreAction::Community, StrId::STR_COMM_HIGHLIGHTS});
    moreItems.push_back({MoreAction::Cache, StrId::STR_WRUI_CACHE_TITLE});
    moreItems.push_back({MoreAction::Shelf, StrId::STR_WRUI_SHELF});
  }
  moreItems.push_back({MoreAction::NightMode, StrId::STR_NIGHT_MODE});
  if (Frontlight.present()) moreItems.push_back({MoreAction::Light, StrId::STR_FRONTLIGHT});
  moreItems.push_back({MoreAction::Shake, StrId::STR_TILT_PAGE_TURN});
  if (!currentPageFootnotes.empty()) moreItems.push_back({MoreAction::Footnotes, StrId::STR_FOOTNOTES});
  if (!borrowed() && highlights_.bookId().empty() && koreaderSyncApplies(bookPath))
    moreItems.push_back({MoreAction::SyncProgress, StrId::STR_KOSYNC_SYNC_NOW});
  moreItems.push_back({MoreAction::ReadingSettings, StrId::STR_HUB_READING});
  moreItems.push_back({MoreAction::GoHome, StrId::STR_GO_HOME_BUTTON});
  moreItems.push_back({MoreAction::DeleteCache, StrId::STR_DELETE_CACHE});
}

void EpubReaderActivity::buildMoreModel() {
  using readerchrome::MoreIcon;
  using readerchrome::RowKind;
  readerchrome::MoreModel& m = moreModel_;
  m = readerchrome::MoreModel{};
  m.title = tr(STR_TOOL_MORE);
  m.tiles[0] = {tr(STR_THEME_ROTATE), MoreIcon::Rotate, false};
  m.tiles[1] = {tr(STR_AUTO_TURN_SHORT), MoreIcon::AutoTurn, automaticPageTurnActive};
  m.tiles[2] = {tr(STR_SCREENSHOT_BUTTON), MoreIcon::Screenshot, false};
  m.tiles[3] = {tr(STR_QR_SHORT), MoreIcon::Qr, false};
  m.tileCount = 4;
  for (const auto& item : moreItems) {
    if (m.rowCount >= readerchrome::kMoreRows) break;
    readerchrome::MoreRow& row = m.rows[m.rowCount++];
    row.label = I18N.get(item.labelId);
    switch (item.action) {
      case MoreAction::Marks:
        row.kind = RowKind::Toggle;
        row.on = highlights_.enabled();
        row.group = 0;
        break;
      case MoreAction::Community:
      case MoreAction::Cache:
      case MoreAction::Shelf:
        row.kind = RowKind::Open;
        row.group = 0;
        if (item.action == MoreAction::Cache && toolbarCacheState_ >= 2) row.value = tr(STR_WRUI_CACHE_DONE_SHORT);
        if (item.action == MoreAction::Shelf && toolbarOnShelf_) row.value = tr(STR_WRUI_ON);
        break;
      case MoreAction::NightMode:
        row.kind = RowKind::Toggle;
        row.on = SETTINGS.screenInverted != 0;
        row.group = 1;
        break;
      case MoreAction::Light:
        row.kind = RowKind::Toggle;
        row.on = Frontlight.isOn();
        row.group = 1;
        break;
      case MoreAction::Shake:
        row.kind = RowKind::Toggle;
        row.on = SETTINGS.tiltPageTurn != CrossPointSettings::TILT_OFF;
        row.group = 1;
        break;
      case MoreAction::SyncProgress:
        row.kind = RowKind::Open;
        row.value = "KOReader";
        row.group = 2;
        break;
      case MoreAction::Footnotes:
      case MoreAction::ReadingSettings:
        row.kind = RowKind::Open;
        row.group = 2;
        break;
      case MoreAction::GoHome:
        row.kind = RowKind::Stepper;  // a plain action
        row.icon = MoreIcon::Home;
        row.group = 3;
        break;
      case MoreAction::DeleteCache:
        row.kind = RowKind::Stepper;
        row.icon = MoreIcon::Trash;
        row.strong = true;
        row.group = 3;
        break;
      default:
        break;
    }
  }
}

void EpubReaderActivity::handleMoreInput(const ReaderToolbarUi::Routed& routed) {
  using readerchrome::Hit;
  if (routed.event == ReaderToolbarUi::Event::Chrome) {
    runMoreTarget(static_cast<Hit>(routed.value), routed.index);
    return;
  }
  if (routed.routed) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    openOverlay(Overlay::Text);  // ‹: back to 主题与设置
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (panelCursorShown) runMoreTarget(themeFocusHit_, themeFocusIndex_);
    return;
  }
  stepCardFocus(mappedInput.wasReleased(MappedInputManager::Button::Up),
                mappedInput.wasReleased(MappedInputManager::Button::Down),
                mappedInput.wasReleased(MappedInputManager::Button::Left),
                mappedInput.wasReleased(MappedInputManager::Button::Right));
}

void EpubReaderActivity::runMoreTarget(const readerchrome::Hit hit, const int index) {
  using readerchrome::Hit;
  if (hit != Hit::MoreClose && hit != Hit::None) {
    themeFocusHit_ = hit;
    themeFocusIndex_ = index;
  }
  switch (hit) {
    case Hit::MoreClose:
      closeOverlayToPage();
      return;
    case Hit::MoreBack:
      openOverlay(Overlay::Text);
      return;
    case Hit::MoreTile: {
      static constexpr MoreAction kTiles[4] = {MoreAction::Rotate, MoreAction::AutoTurn, MoreAction::Screenshot,
                                               MoreAction::ShowQr};
      if (index >= 0 && index < 4) activateMore(kTiles[index]);
      return;
    }
    case Hit::MoreRow:
      if (index >= 0 && index < static_cast<int>(moreItems.size())) activateMore(moreItems[index].action);
      return;
    default:
      return;
  }
}

void EpubReaderActivity::activateMore(const MoreAction action) {
  {
    RenderLock lock;  // several actions launch screens that paint the framebuffer
    settleOverlayRefresh();
  }
  switch (action) {
    case MoreAction::Cache:
      runToolbarTop(ReaderToolbarUi::TopCache);
      return;
    case MoreAction::Shelf:
      runToolbarTop(ReaderToolbarUi::TopShelf);
      return;
    case MoreAction::Marks:
      highlights_.setEnabled(!highlights_.enabled());
      discardOverlayPage();
      requestUpdate();  // the page with (or without) the marks, the card over it
      return;
    case MoreAction::Shake:
      SETTINGS.tiltPageTurn = SETTINGS.tiltPageTurn == CrossPointSettings::TILT_OFF ? CrossPointSettings::TILT_NORMAL
                                                                                    : CrossPointSettings::TILT_OFF;
      SETTINGS.saveToFile();
      redrawOverlay();
      return;
    case MoreAction::Rotate:
      showOrientationPopup();
      return;
    case MoreAction::AutoTurn: {
      // On: back to the page, turning at the rate last picked (3 pages a minute until one is). Off: stays.
      if (!automaticPageTurnActive) {
        std::vector<std::string> labels;
        labels.reserve(std::size(PAGE_TURN_RATES));
        labels.emplace_back(tr(STR_STATE_OFF));
        for (size_t i = 1; i < std::size(PAGE_TURN_RATES); ++i) labels.push_back(std::to_string(PAGE_TURN_RATES[i]));
        overlayPopup.show(StrId::STR_AUTO_TURN_PAGES_PER_MIN, labels, autoTurnOption ? autoTurnOption : 2,
                          [this](int idx) {
                            autoTurnOption = idx;
                            toggleAutoPageTurn(static_cast<uint8_t>(idx));
                          });
        paintOverlayPopup();
        return;
      }
      autoTurnOption = 0;
      toggleAutoPageTurn(0);
      redrawOverlay();
      return;
    }
    case MoreAction::NightMode:
      SETTINGS.screenInverted = SETTINGS.screenInverted == 0 ? 1 : 0;
      SETTINGS.saveToFile();
      discardOverlayPage();
      requestUpdate();
      return;
    case MoreAction::Light: {
      const bool lightOn = !Frontlight.isOn();
      Frontlight.setOn(lightOn);
      SETTINGS.frontlightOn = lightOn ? 1 : 0;
      SETTINGS.saveToFile();
      redrawOverlay();
      return;
    }
    case MoreAction::Community:
      openCommunity(nullptr, /*myNotes=*/false);
      return;
    default:
      break;
  }
  // Leaf actions open their own screen or leave the reader: the overlay closes first.
  overlay = Overlay::None;
  frostShown_ = false;
  discardOverlayPage();
  toolbarUi.reset();
  runMoreAction(action);
  if (action != MoreAction::GoHome && action != MoreAction::DeleteCache) requestUpdate();
}
