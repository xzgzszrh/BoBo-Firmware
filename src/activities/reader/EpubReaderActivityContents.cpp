#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Utf8.h>
#include <bobo/log.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "EpubReaderActivity.h"
#include "MappedInputManager.h"
#include "ReaderChromeUi.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/WeReadInstall.h"
#include "util/BookmarkFile.h"

// 目录: a card over the frosted page. 章节 | 书签 | 笔记 (笔记: a 微信读书
// book's own highlights and the popular ones), the book's progress and 跳转 at its foot. 书签 are
// managed here: add / remove this page's, hold one for 跳到这里 / 重命名 / 删除, 编辑 to delete several.
// A layer (a held row's menu, the percent card, a confirmation) goes over the card frosted again.

namespace {
int pct(const float fraction) { return std::clamp(static_cast<int>(fraction * 100.0f + 0.5f), 0, 100); }
}  // namespace

void EpubReaderActivity::openContents() {
  tocLayer_ = TocLayer::List;
  layerFrosted_ = false;
  tocEditing_ = false;
  tocTicked_.clear();
  tocHeld_ = -1;
  // 书签 in book order.
  tocMarks_.clear();
  for (size_t i = 0; i < cachedBookmarks.size(); ++i) tocMarks_.push_back(static_cast<uint16_t>(i));
  std::stable_sort(tocMarks_.begin(), tocMarks_.end(), [this](const uint16_t a, const uint16_t b) {
    return cachedBookmarks[a].percentage < cachedBookmarks[b].percentage;
  });
  setTocTab(tocOpenTab_);
  tocOpenTab_ = 0;
}

int EpubReaderActivity::tocItemCount() const {
  switch (tocTab_) {
    case 0:
      return epub ? epub->getTocItemsCount() : 0;
    case 1:
      return static_cast<int>(tocMarks_.size());
    default:
      return 2;  // 我的划线和想法, 热门划线
  }
}

void EpubReaderActivity::setTocTab(const int tab) {
  const bool weread = !highlights_.bookId().empty() && weread::installed();
  tocTab_ = std::clamp(tab, 0, weread ? 2 : 1);
  tocEditing_ = false;
  tocTicked_.clear();
  tocShown_ = 0;
  // 章节 opens with the chapter being read a couple of rows down; the others at their start.
  tocFirst_ = tocTab_ == 0 ? std::max(0, currentTocIndex() - 2) : 0;
  themeFocusHit_ = readerchrome::Hit::TocTab;
  themeFocusIndex_ = tocTab_;
}

int EpubReaderActivity::tocEntryAt(const float fraction) const {
  if (!epub) return -1;
  int best = -1;
  for (int i = 0; i < epub->getTocItemsCount(); ++i) {
    const auto item = epub->getTocItem(i);
    if (item.spineIndex < 0) continue;
    if (epub->calculateProgress(item.spineIndex, 0.0f) <= fraction + 0.0005f) best = i;
  }
  return best;
}

void EpubReaderActivity::buildTocModel() {
  using readerchrome::TocKind;
  readerchrome::TocModel& m = tocModel_;
  m = readerchrome::TocModel{};
  const bool weread = !highlights_.bookId().empty() && weread::installed();
  const int pageCount = section ? section->estimatedTotalPages() : 0;
  const int page = section ? section->currentPage + 1 : 1;
  const float chapterProgress = pageCount > 0 ? static_cast<float>(page) / static_cast<float>(pageCount) : 0.0f;
  const float book = epub->calculateProgress(currentSpineIndex, chapterProgress);
  tocTitle_ = getBookTitle();
  char buf[160];
  snprintf(buf, sizeof(buf), tr(STR_TOC_SUB_FMT), currentChapterTitle().c_str(), page, std::max(1, pageCount), pct(book));
  tocSubtitle_ = buf;
  m.title = tocTitle_.c_str();
  m.subtitle = tocSubtitle_.c_str();
  static char marksTab[24];
  snprintf(marksTab, sizeof(marksTab), tr(STR_TOC_TAB_MARKS_FMT), static_cast<int>(tocMarks_.size()));
  m.tabs[0] = tr(STR_TOC_TAB_CHAPTERS);
  m.tabs[1] = marksTab;
  m.tabs[2] = tr(STR_TOC_TAB_NOTES);
  m.tabCount = weread ? 3 : 2;
  m.tab = tocTab_;
  snprintf(buf, sizeof(buf), "%d%%", pct(book));
  tocPercent_ = buf;
  m.percent = tocPercent_.c_str();
  m.permille = static_cast<int>(book * 1000.0f + 0.5f);
  m.jump = tr(STR_TOC_JUMP);

  const int count = tocItemCount();
  tocFirst_ = std::clamp(tocFirst_, 0, std::max(0, count - 1));
  int n = 0;
  if (tocTab_ == 0) {
    m.kind = TocKind::Chapters;
    const int current = currentTocIndex();
    for (int i = tocFirst_; i < count && n < readerchrome::kTocRows; ++i, ++n) {
      const auto item = epub->getTocItem(i);
      tocText_[n][0] = item.title;
      snprintf(buf, sizeof(buf), "%d%%", item.spineIndex >= 0 ? pct(epub->calculateProgress(item.spineIndex, 0.0f)) : 0);
      tocText_[n][2] = buf;
      readerchrome::TocRow& row = m.rows[n];
      row.title = tocText_[n][0].c_str();
      row.value = tocText_[n][2].c_str();
      row.level = static_cast<uint8_t>(item.level > 1 ? item.level - 1 : 0);
      row.current = i == current;
    }
  } else if (tocTab_ == 1) {
    m.kind = TocKind::Bookmarks;
    m.rightAction = tocMarks_.empty() ? nullptr : tocEditing_ ? tr(STR_DONE) : tr(STR_TOC_EDIT);
    m.editing = tocEditing_;
    if (tocEditing_) {
      m.leftAction = tr(STR_TOC_SELECT_ALL);
      int ticked = 0;
      for (const uint8_t t : tocTicked_) ticked += t ? 1 : 0;
      snprintf(buf, sizeof(buf), tr(STR_TOC_DELETE_FMT), ticked);
      tocDelete_ = buf;
      m.deleteLabel = ticked ? tocDelete_.c_str() : nullptr;
    } else if (tocFirst_ == 0) {
      m.addLabel = currentPageBookmarked ? tr(STR_TOC_REMOVE_MARK) : tr(STR_TOC_ADD_MARK);
      m.addRemoves = currentPageBookmarked;
      m.addValue = tocPercent_.c_str();
    }
    m.empty = tr(STR_TOC_NO_MARKS);
    m.hint = tr(STR_TOC_MARKS_HINT);
    for (int i = tocFirst_; i < count && n < readerchrome::kTocRows; ++i, ++n) {
      const BookmarkEntry& mark = cachedBookmarks[tocMarks_[i]];
      tocText_[n][0] = mark.name.empty() ? mark.summary : mark.name;
      if (tocText_[n][0].empty()) tocText_[n][0] = tr(STR_UNNAMED);
      const int entry = tocEntryAt(mark.percentage);
      tocText_[n][1] = entry >= 0 ? epub->getTocItem(entry).title : std::string();
      snprintf(buf, sizeof(buf), "%d%%", pct(mark.percentage));
      tocText_[n][2] = buf;
      readerchrome::TocRow& row = m.rows[n];
      row.title = tocText_[n][0].c_str();
      row.sub = tocText_[n][1].empty() ? nullptr : tocText_[n][1].c_str();
      row.value = tocText_[n][2].c_str();
      row.selected = static_cast<size_t>(i) < tocTicked_.size() && tocTicked_[i];
    }
  } else {
    // 笔记: a 微信读书 book's own highlights and thoughts, and the popular ones (their own screens).
    m.kind = TocKind::Chapters;
    const StrId labels[2] = {StrId::STR_TOC_MY_NOTES, StrId::STR_COMM_HIGHLIGHTS};
    for (int i = 0; i < 2; ++i, ++n) {
      tocText_[n][0] = I18N.get(labels[i]);
      tocText_[n][2].clear();
      m.rows[n].title = tocText_[n][0].c_str();
      m.rows[n].chevron = true;
    }
  }
  m.rowCount = n;
  // Screens of the list: the rows the last drawing fit (an estimate until then).
  const int per = std::max(1, tocShown_ > 0 ? tocShown_ : (tocTab_ == 1 ? 6 : 12));
  m.pages = std::max(1, (count + per - 1) / per);
  m.page = std::min(m.pages - 1, (tocFirst_ + per - 1) / per);
  m.earlierPages = tocFirst_ > 0;
  m.morePages = tocFirst_ + per < count;
}

void EpubReaderActivity::renderContentsCard() {
  if (backdropDirty_) {
    backdropDirty_ = false;
    layerFrosted_ = false;
    frostBackdrop();
  }
  auto& targets = toolbarUi->beginChrome();
  if (tocLayer_ == TocLayer::List || !layerFrosted_) {
    buildTocModel();
    tocModel_.focusHit = panelCursorShown && tocLayer_ == TocLayer::List ? themeFocusHit_ : readerchrome::Hit::None;
    tocModel_.focusIndex = themeFocusIndex_;
    const int shown = readerchrome::drawTocCard(renderer, tocModel_, targets);
    if (shown != tocShown_) {
      // The pager's numbers were an estimate: draw again with what fits (the card covers the same area).
      tocShown_ = shown;
      buildTocModel();
      tocModel_.focusHit = panelCursorShown && tocLayer_ == TocLayer::List ? themeFocusHit_ : readerchrome::Hit::None;
      tocModel_.focusIndex = themeFocusIndex_;
      tocShown_ = readerchrome::drawTocCard(renderer, tocModel_, toolbarUi->beginChrome());
    }
  }
  if (tocLayer_ == TocLayer::List) return;
  if (!layerFrosted_) {
    layerFrosted_ = true;
    if (frostBackdrop()) overlayHalf_ = true;  // the card goes under the glass too: new glass, HALF
  }
  const readerchrome::Hit fh = panelCursorShown ? themeFocusHit_ : readerchrome::Hit::None;
  auto& layerTargets = toolbarUi->beginChrome();
  switch (tocLayer_) {
    case TocLayer::Menu: {
      readerchrome::MenuModel menu;
      const int row = tocHeld_ - tocFirst_;
      menu.row = readerchrome::tocRowBox(row);
      if (row >= 0 && row < readerchrome::kTocRows) {
        menu.title = tocText_[row][0].c_str();
        menu.sub = tocText_[row][1].empty() ? nullptr : tocText_[row][1].c_str();
        menu.value = tocText_[row][2].c_str();
      }
      menu.items[0] = tr(STR_TOC_GO_HERE);
      menu.items[1] = tr(STR_RENAME);
      menu.items[2] = tr(STR_DELETE);
      menu.itemCount = 3;
      menu.danger = 2;
      menu.focusHit = fh;
      menu.focusIndex = themeFocusIndex_;
      readerchrome::drawMenuCard(renderer, menu, layerTargets);
      break;
    }
    case TocLayer::Jump: {
      readerchrome::JumpModel jump;
      jump.title = tr(STR_TOC_JUMP_TITLE);
      jump.percent = jumpPercent_;
      jump.currentPermille = tocModel_.permille;
      char now[32];
      snprintf(now, sizeof(now), tr(STR_TOC_NOW_FMT), tocModel_.permille / 10);
      jumpNow_ = now;
      jump.currentLabel = jumpNow_.c_str();
      const int entry = tocEntryAt(static_cast<float>(jumpPercent_) / 100.0f);
      jumpLands_ = entry >= 0 ? epub->getTocItem(entry).title : std::string();
      jump.lands = jumpLands_.empty() ? nullptr : jumpLands_.c_str();
      jump.clear = tr(STR_TOC_CLEAR);
      jump.cancel = tr(STR_CANCEL);
      jump.go = tr(STR_TOC_JUMP);
      jump.focusHit = fh;
      jump.focusIndex = themeFocusIndex_;
      readerchrome::drawJumpCard(renderer, jump, layerTargets);
      break;
    }
    case TocLayer::Alert: {
      int ticked = 0;
      for (const uint8_t t : tocTicked_) ticked += t ? 1 : 0;
      char title[64];
      snprintf(title, sizeof(title), tr(STR_TOC_DELETE_TITLE_FMT), ticked);
      tocDelete_ = title;
      readerchrome::AlertModel alert;
      alert.title = tocDelete_.c_str();
      alert.message = tr(STR_TOC_DELETE_MSG);
      alert.buttons[0] = tr(STR_CANCEL);
      alert.buttons[1] = tr(STR_DELETE);
      alert.buttonCount = 2;
      alert.focusHit = fh;
      alert.focusIndex = themeFocusIndex_;
      readerchrome::drawAlertCard(renderer, alert, layerTargets);
      break;
    }
    default:
      break;
  }
}

void EpubReaderActivity::pageToc(const int direction) {
  const int count = tocItemCount();
  const int per = std::max(1, tocShown_);
  const int first = direction > 0 ? tocFirst_ + per : std::max(0, tocFirst_ - per);
  if (first >= count || first == tocFirst_) return;
  tocFirst_ = first;
  redrawOverlay();
}

// Leaving the card: back on the page as it was, or for a page that changed under it (a jump), drawn anew with
// a HALF refresh that clears the frosted dots.
void EpubReaderActivity::leaveCardTo(const bool pageChanged) {
  if (!pageChanged) {
    closeOverlayToPage();
    return;
  }
  overlay = Overlay::None;
  tocLayer_ = TocLayer::List;
  overlayPopup.dismiss();
  {
    RenderLock lock;
    settleOverlayRefresh();
  }
  toolbarUi.reset();
  discardOverlayPage();
  if (frostShown_) renderer.promoteNextRefresh(HalDisplay::HALF_REFRESH);
  frostShown_ = false;
  previewShown_ = false;
  requestUpdate();
}

void EpubReaderActivity::gotoBookmark(const BookmarkEntry& mark) {
  const int spine = mark.computedSpineIndex;
  const bool validSpine = spine >= 0 && spine < epub->getSpineItemsCount();
  if (!validSpine || (!mark.hasVisibleTextOffset && mark.computedChapterPageCount == 0)) {
    leaveCardTo(true);
    jumpToPercent(pct(mark.percentage));
    return;
  }
  {
    RenderLock lock;
    clearDeferredReposition();
    const int page = static_cast<int>(mark.computedChapterProgress);
    if (mark.hasVisibleTextOffset && section && currentSpineIndex == spine) {
      section->currentPage = section->getPageForVisibleTextOffset(mark.visibleTextOffset).value_or(std::max(0, page));
    } else if (mark.hasVisibleTextOffset) {
      currentSpineIndex = spine;
      pendingOffsetJump = mark.visibleTextOffset;
      nextPageNumber = std::max(0, page);
      resetSection();
    } else if (currentSpineIndex != spine) {
      currentSpineIndex = spine;
      nextPageNumber = page;
      resetSection();
    } else if (section) {
      section->currentPage = std::max(0, page);
    } else {
      nextPageNumber = page;
    }
  }
  leaveCardTo(true);
}

void EpubReaderActivity::deleteTickedBookmarks() {
  std::vector<uint16_t> gone;
  for (size_t i = 0; i < tocTicked_.size() && i < tocMarks_.size(); ++i)
    if (tocTicked_[i]) gone.push_back(tocMarks_[i]);
  std::sort(gone.rbegin(), gone.rend());
  for (const uint16_t i : gone)
    if (i < cachedBookmarks.size()) cachedBookmarks.erase(cachedBookmarks.begin() + i);
  if (!BookmarkFile::save(epub->getPath(), cachedBookmarks)) LOG_ERR("ERS", "Failed to save bookmarks");
  updateBookmarkFlag();
  const int tab = tocTab_;
  openContents();  // the list in book order again
  setTocTab(tab);
}

void EpubReaderActivity::renameBookmark(const int position) {
  if (position < 0 || position >= static_cast<int>(tocMarks_.size())) return;
  const uint16_t index = tocMarks_[position];
  const std::string current = cachedBookmarks[index].name;
  overlay = Overlay::None;
  overlayPopup.dismiss();
  discardOverlayPage();
  frostShown_ = false;
  {
    RenderLock lock;
    settleOverlayRefresh();
  }
  startActivityForResult(
      std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_RENAME), current,
                                              BookmarkEntry::MAX_NAME_LENGTH, InputType::Text),
      [this, index](const ActivityResult& result) {
        if (!result.isCancelled && index < cachedBookmarks.size()) {
          cachedBookmarks[index].name = std::get<KeyboardResult>(result.data).text;
          if (!BookmarkFile::save(epub->getPath(), cachedBookmarks)) LOG_ERR("ERS", "Failed to save bookmarks");
        }
        // Back on the card's 书签 tab: renderBook() draws the page, frosts it and puts the card over it.
        tocOpenTab_ = 1;
        openContents();
        overlay = Overlay::Contents;
        if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
        toolbarUi->begin();
        panelCursorShown = !mappedInput.hasTouch();
        requestUpdate();
      });
}

void EpubReaderActivity::openJump() {
  jumpPercent_ = tocModel_.permille / 10;
  jumpTyped_ = false;
  tocLayer_ = TocLayer::Jump;
  layerFrosted_ = false;
  themeFocusHit_ = readerchrome::Hit::JumpGo;
  themeFocusIndex_ = 0;
  redrawOverlay();
}

void EpubReaderActivity::activateTocRow(const int row, const bool hold) {
  const int item = tocFirst_ + row;
  if (item < 0 || item >= tocItemCount()) return;
  if (tocTab_ == 0) {
    gotoTocEntry(item);
    leaveCardTo(true);
    return;
  }
  if (tocTab_ == 2) {
    {
      RenderLock lock;
      settleOverlayRefresh();
    }
    openCommunity(nullptr, /*myNotes=*/item == 0);
    return;
  }
  // 书签.
  if (tocEditing_) {
    if (tocTicked_.size() < tocMarks_.size()) tocTicked_.resize(tocMarks_.size(), 0);
    tocTicked_[item] = tocTicked_[item] ? 0 : 1;
    redrawOverlay();
    return;
  }
  if (hold) {
    tocHeld_ = item;
    tocLayer_ = TocLayer::Menu;
    layerFrosted_ = false;
    themeFocusHit_ = readerchrome::Hit::MenuItem;
    themeFocusIndex_ = 0;
    redrawOverlay();
    return;
  }
  gotoBookmark(cachedBookmarks[tocMarks_[item]]);
}

void EpubReaderActivity::runContentsTarget(const readerchrome::Hit hit, const int index, const int permille,
                                           const bool hold) {
  using readerchrome::Hit;
  if (hit != Hit::None && hit != Hit::TocClose && hit != Hit::MenuDismiss) {
    themeFocusHit_ = hit;
    themeFocusIndex_ = index;
  }
  const auto backToList = [this] {
    tocLayer_ = TocLayer::List;
    layerFrosted_ = false;
    repaintOverlayFromPage();  // the page frosted again, the card over it
  };
  switch (hit) {
    case Hit::TocClose:
      closeOverlayToPage();
      return;
    case Hit::TocTab:
      if (index == tocTab_) return;
      setTocTab(index);
      redrawOverlay();
      return;
    case Hit::TocRow:
      activateTocRow(index, hold);
      return;
    case Hit::TocAdd:
      addBookmark();  // this page's: added or removed
      openContents();
      setTocTab(1);
      requestUpdate();
      return;
    case Hit::TocEdit:
      tocEditing_ = !tocEditing_;
      tocTicked_.assign(tocMarks_.size(), 0);
      redrawOverlay();
      return;
    case Hit::TocSelectAll: {
      const bool all = std::all_of(tocTicked_.begin(), tocTicked_.end(), [](const uint8_t t) { return t != 0; }) &&
                       tocTicked_.size() == tocMarks_.size();
      tocTicked_.assign(tocMarks_.size(), all ? 0 : 1);
      redrawOverlay();
      return;
    }
    case Hit::TocDelete:
      tocLayer_ = TocLayer::Alert;
      layerFrosted_ = false;
      themeFocusHit_ = Hit::AlertButton;
      themeFocusIndex_ = 1;
      redrawOverlay();
      return;
    case Hit::TocPage:
      pageToc(index);
      return;
    case Hit::TocTrack:
      if (permille < 0) return;
      leaveCardTo(true);
      jumpToProgress(static_cast<float>(permille) / 1000.0f);
      return;
    case Hit::TocJump:
      openJump();
      return;
    // A held 书签's menu.
    case Hit::MenuDismiss:
      backToList();
      return;
    case Hit::MenuItem:
      if (tocHeld_ < 0 || tocHeld_ >= static_cast<int>(tocMarks_.size())) {
        backToList();
        return;
      }
      if (index == 0) {
        gotoBookmark(cachedBookmarks[tocMarks_[tocHeld_]]);
      } else if (index == 1) {
        renameBookmark(tocHeld_);
      } else {
        tocTicked_.assign(tocMarks_.size(), 0);
        tocTicked_[tocHeld_] = 1;
        deleteTickedBookmarks();
        backToList();
      }
      return;
    // 跳转到.
    case Hit::JumpKey:
      if (index == 10) {
        jumpPercent_ = 0;
      } else if (index == 11) {
        jumpPercent_ /= 10;
      } else if (!jumpTyped_) {
        jumpPercent_ = index;
      } else {
        jumpPercent_ = std::min(100, jumpPercent_ * 10 + index);
      }
      jumpTyped_ = index <= 9 || jumpTyped_;
      redrawOverlay();
      return;
    case Hit::JumpMinus:
    case Hit::JumpPlus:
      jumpPercent_ = std::clamp(jumpPercent_ + (hit == Hit::JumpPlus ? 1 : -1), 0, 100);
      jumpTyped_ = false;
      redrawOverlay();
      return;
    case Hit::JumpTrack:
      if (permille < 0) return;
      jumpPercent_ = std::clamp((permille + 5) / 10, 0, 100);
      jumpTyped_ = false;
      redrawOverlay();
      return;
    case Hit::JumpCancel:
      backToList();
      return;
    case Hit::JumpGo: {
      const int to = jumpPercent_;
      leaveCardTo(true);
      jumpToPercent(to);
      return;
    }
    // Confirm deleting the ticked 书签.
    case Hit::AlertButton:
      if (index == 1) {
        deleteTickedBookmarks();
        setTocTab(1);
      }
      backToList();
      return;
    default:
      return;
  }
}

void EpubReaderActivity::handleContentsInput(const ReaderToolbarUi::Routed& routed) {
  using readerchrome::Hit;
  if (routed.event == ReaderToolbarUi::Event::Chrome) {
    runContentsTarget(static_cast<Hit>(routed.value), routed.index, routed.permille, routed.hold);
    return;
  }
  // Swipe up / down turns the list's screen; left / right the tab.
  if (tocLayer_ == TocLayer::List) {
    const auto swipe = mappedInput.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
      pageToc(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
      return;
    }
    if (swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Right) {
      runContentsTarget(Hit::TocTab, tocTab_ + (swipe == MappedInputManager::SwipeDir::Left ? 1 : -1), -1, false);
      return;
    }
  }
  if (routed.routed) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (tocLayer_ != TocLayer::List) {
      runContentsTarget(tocLayer_ == TocLayer::Menu ? Hit::MenuDismiss : Hit::JumpCancel, 0, -1, false);
    } else if (tocEditing_) {
      runContentsTarget(Hit::TocEdit, 0, -1, false);
    } else {
      closeOverlayToPage();
    }
    return;
  }
  const bool left = mappedInput.wasReleased(MappedInputManager::Button::Left);
  const bool right = mappedInput.wasReleased(MappedInputManager::Button::Right);
  if ((left || right) && panelCursorShown) {
    if (themeFocusHit_ == Hit::TocTrack) {
      leaveCardTo(true);
      jumpToProgress(std::clamp(tocModel_.permille + (right ? 10 : -10), 0, 1000) / 1000.0f);
      return;
    }
    if (themeFocusHit_ == Hit::JumpTrack) {
      runContentsTarget(right ? Hit::JumpPlus : Hit::JumpMinus, 0, -1, false);
      return;
    }
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (panelCursorShown) runContentsTarget(themeFocusHit_, themeFocusIndex_, -1, confirmHeld());
    else stepCardFocus(false, false, false, true);
    return;
  }
  const bool up = mappedInput.wasReleased(MappedInputManager::Button::Up);
  const bool down = mappedInput.wasReleased(MappedInputManager::Button::Down);
  // At the list's last (first) row Down (Up) turns its screen.
  if (tocLayer_ == TocLayer::List && panelCursorShown && themeFocusHit_ == Hit::TocRow && (up || down)) {
    if (down && themeFocusIndex_ >= tocShown_ - 1 && tocFirst_ + tocShown_ < tocItemCount()) {
      themeFocusIndex_ = 0;
      pageToc(1);
      return;
    }
    if (up && themeFocusIndex_ == 0 && tocFirst_ > 0) {
      pageToc(-1);
      themeFocusIndex_ = std::max(0, tocShown_ - 1);
      redrawOverlay();
      return;
    }
  }
  stepCardFocus(up, down, left, right);
}
