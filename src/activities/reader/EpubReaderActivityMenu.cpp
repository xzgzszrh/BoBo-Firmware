#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "EpubReaderBookmarksActivity.h"
#include "EpubReaderFootnoteSelectActivity.h"
#include "EpubReaderPercentSelectionActivity.h"
#include "QrDisplayActivity.h"
#include "SdCardFontSystem.h"
#include "activities/settings/SettingsActivity.h"
#include "util/BookmarkFile.h"
#include "util/BookmarkUtil.h"
#include "reading/KOReaderEntry.h"
#include <bobo/time.h>
namespace {
constexpr size_t initialBookmarkCacheCapacity = 16;
constexpr float bookmarkProgressEpsilon = 0.0001f;

struct ProgressRange {
  float start;
  float end;
};

ProgressRange getPageProgressRange(const std::shared_ptr<Epub>& epub, const int spineIndex, const int page,
                                   const int pageCount) {
  if (pageCount <= 1) {
    return {epub->calculateProgress(spineIndex, 0.0f), epub->calculateProgress(spineIndex, 1.0f)};
  }

  const float step = 1.0f / static_cast<float>(pageCount - 1);
  const float anchor = std::clamp(static_cast<float>(page) * step, 0.0f, 1.0f);
  const float start = std::max(0.0f, anchor - (step * 0.5f));
  const float end = std::min(1.0f, anchor + (step * 0.5f));
  return {epub->calculateProgress(spineIndex, start), epub->calculateProgress(spineIndex, end)};
}

bool bookmarkMatchesProgress(const BookmarkEntry& bookmark, const int spineIndex, const int page, const int pageCount,
                             const ProgressRange& pageRange) {
  if (bookmark.computedSpineIndex == spineIndex && bookmark.computedChapterPageCount == pageCount &&
      bookmark.computedChapterProgress == page) {
    return true;
  }

  const float bookmarkProgress = std::clamp(bookmark.percentage, 0.0f, 1.0f);
  return bookmarkProgress + bookmarkProgressEpsilon >= pageRange.start &&
         bookmarkProgress - bookmarkProgressEpsilon <= pageRange.end;
}

struct PageOrigin {
  int left;
  int top;
};

// Top-left corner of the page text as renderBook() lays it out.
PageOrigin pageOrigin(GfxRenderer& renderer) {
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  return {left + SETTINGS.screenMargin, top + SETTINGS.screenMargin};
}
}  // namespace

// Back to the toolbar from a child screen (footnotes, bookmarks, go-to-percent
// cancelled): the framebuffer holds that screen, not the page, so re-render the
// page and let renderBook() put the toolbar on top. The in-reader fast path is
// openOverlay().
void EpubReaderActivity::openReaderMenu() {
  turnBackpressure_.clear();
  overlay = Overlay::Toolbar;
  focusedTool = 0;
  panelHoldJumped = false;
  panelCursorShown = !mappedInput.hasTouch();
  if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
  toolbarUi->begin();
  discardOverlayPage();
  requestUpdate();
}

// The 更多 panel's actions that leave the panel: a child screen or a one-shot.
void EpubReaderActivity::runMoreAction(const MoreAction action) {
  switch (action) {
    case MoreAction::Footnotes:
      openFootnoteSelect(true);
      break;
    case MoreAction::Community:
      openCommunity();
      break;
    case MoreAction::GoToPercent: {
      const int initialPercent = bookPercentFor(chapterPosition());
      startActivityForResult(
          std::make_unique<EpubReaderPercentSelectionActivity>(renderer, mappedInput, initialPercent),
          [this](const ActivityResult& result) {
            if (result.isCancelled) {
              openReaderMenu();
            } else {
              jumpToPercent(std::get<PercentResult>(result.data).percent);
            }
          });
      break;
    }
    case MoreAction::ShowQr: {
      if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
        std::string fullText = section->getTextFromSectionFile();
        if (!fullText.empty()) {
          startActivityForResult(std::make_unique<QrDisplayActivity>(renderer, mappedInput, std::move(fullText)),
                                 [this](const ActivityResult&) { openReaderMenu(); });
          break;
        }
      }
      requestUpdate();
      break;
    }
    case MoreAction::ReadingSettings: {
      // The same 设置 › 阅读 page as everywhere else; back on the page, the
      // book picks up what changed (a section with unchanged settings reloads
      // from its cache).
      auto page = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, SettingPage::Reading);
      if (!page) {
        LOG_ERR("ERA", "OOM: SettingsActivity");
        break;
      }
      startActivityForResult(std::move(page), [this](const ActivityResult&) {
        applyOrientation(SETTINGS.orientation);
        applyReaderTextSettings();
        requestUpdate();
      });
      break;
    }
    case MoreAction::SyncProgress: {
      // 同步进度: on 用云端进度 the screen hands back where to go.
      auto sync = makeKOReaderSyncNowActivity(renderer, mappedInput, bookPath);
      if (!sync) break;
      startActivityForResult(std::move(sync), [this](const ActivityResult& result) {
        if (!result.isCancelled && std::holds_alternative<ProgressChangeResult>(result.data)) {
          const auto& moved = std::get<ProgressChangeResult>(result.data);
          reading::ReaderTarget target;
          target.spine = moved.spineIndex;
          if (moved.hasVisibleTextOffset) target.visibleOffset = moved.visibleTextOffset;
          applyProgressTarget(target);
        }
        requestUpdate();
      });
      break;
    }
    case MoreAction::GoHome:
      onGoHome();
      return;
    case MoreAction::DeleteCache: {
      {
        RenderLock lock;
        if (section) {
          const uint16_t backupSpine = currentSpineIndex;
          const uint16_t backupPage = section->currentPage;
          const uint16_t backupPageCount = section->pageCount;
          resetSection();
          // The book's font (使用出版方字体) reads files in that cache: closed before it goes.
          sdFontSystem.closeBook(static_cast<ReaderActivity*>(this), renderer);
          epub->clearCache();
          epub->setupCacheDir();
          if (!saveProgress(backupSpine, backupPage, backupPageCount)) {
            LOG_ERR("ERS", "Failed to save progress before cache clear");
          }
        }
      }
      onGoHome();
      return;
    }
    case MoreAction::Screenshot: {
      {
        RenderLock lock;
        pendingScreenshot = true;
      }
      requestUpdate();
      break;
    }
    case MoreAction::Bookmarks:
      startActivityForResult(
          std::make_unique<EpubReaderBookmarksActivity>(renderer, mappedInput, epub, epub->getPath()),
          [this](const ActivityResult& result) {
            loadCachedBookmarks();
            if (result.isCancelled) {
              openReaderMenu();
              return;
            }
            const auto& target = std::get<ProgressChangeResult>(result.data);
            const bool hasOffset =
                target.hasVisibleTextOffset && target.spineIndex >= 0 && target.spineIndex < epub->getSpineItemsCount();
            // A bookmark without an offset or page hints: its book percentage.
            if (!hasOffset && target.totalPages <= 0) {
              jumpToPercent(static_cast<int>(target.percentage * 100.0f + 0.5f));
              return;
            }
            {
              RenderLock lock;
              clearDeferredReposition();
              if (hasOffset && section && currentSpineIndex == target.spineIndex) {
                const auto page = section->getPageForVisibleTextOffset(target.visibleTextOffset);
                section->currentPage = page.value_or(std::max(0, target.page));
              } else if (hasOffset) {
                currentSpineIndex = target.spineIndex;
                pendingOffsetJump = target.visibleTextOffset;
                nextPageNumber = std::max(0, target.page);
                resetSection();
              } else if (currentSpineIndex != target.spineIndex) {
                currentSpineIndex = target.spineIndex;
                nextPageNumber = target.page;
                resetSection();
              } else if (section) {
                section->currentPage = std::max(0, target.page);
              } else {
                nextPageNumber = target.page;
              }
            }
            requestUpdate();
          });
      break;
    default:
      break;
  }
}

void EpubReaderActivity::openFootnoteSelect(const bool reopenMenuOnCancel) {
  if (!section || currentPageFootnotes.empty()) return;
  if (currentPageFootnotes.size() == 1) {
    navigateToHref(currentPageFootnotes[0].href, true);
    return;
  }

  auto page = section->loadPage(section->currentPage);
  if (!page) return;

  const PageOrigin origin = pageOrigin(renderer);
  auto selector = makeUniqueNoThrow<EpubReaderFootnoteSelectActivity>(renderer, mappedInput, std::move(page),
                                                                      origin.left, origin.top);
  if (!selector) {
    LOG_ERR("ERA", "OOM: EpubReaderFootnoteSelectActivity");
    return;
  }
  startActivityForResult(std::move(selector), [this, reopenMenuOnCancel](const ActivityResult& result) {
    if (result.isCancelled) {
      if (reopenMenuOnCancel) {
        openReaderMenu();
      } else {
        requestUpdate();
      }
      return;
    }
    const auto& footnoteResult = std::get<FootnoteResult>(result.data);
    navigateToHref(footnoteResult.href, true);
    requestUpdate();
  });
}

void EpubReaderActivity::loadCachedBookmarks() {
  cachedBookmarks.clear();
  if (cachedBookmarks.capacity() < initialBookmarkCacheCapacity) {
    cachedBookmarks.reserve(initialBookmarkCacheCapacity);
  }
  BookmarkFile::load(epub->getPath(), cachedBookmarks);
  updateBookmarkFlag();
}

void EpubReaderActivity::addBookmark() {
  if (!section) return;
  LOG_DBG("ERS", "Toggle bookmark at spine %d, page %d", currentSpineIndex, section->currentPage);
  int currentPage;
  int pageCount;
  {
    RenderLock lock;
    pageCount = section->estimatedTotalPages();
    currentPage = section->currentPage;
  }

  const ProgressRange pageRange = getPageProgressRange(epub, currentSpineIndex, currentPage, pageCount);

  const size_t bookmarkCountBeforeToggle = cachedBookmarks.size();
  cachedBookmarks.erase(std::remove_if(cachedBookmarks.begin(), cachedBookmarks.end(),
                                       [&](const BookmarkEntry& b) {
                                         return bookmarkMatchesProgress(b, currentSpineIndex, currentPage, pageCount,
                                                                        pageRange);
                                       }),
                        cachedBookmarks.end());
  if (cachedBookmarks.size() != bookmarkCountBeforeToggle) {
    bookmarkRemoved = true;
    currentPageBookmarked = false;
  } else {
    std::string pageText;
    if (currentPage >= 0 && currentPage < pageCount) {
      pageText = section->getTextFromSectionFile();
    }
    BookmarkEntry entry;
    const float chapterFraction =
        pageCount > 0 ? static_cast<float>(currentPage) / static_cast<float>(pageCount) : 0.0f;
    entry.percentage = epub->calculateProgress(currentSpineIndex, chapterFraction);
    entry.summary = BookmarkUtil::sanitizeBookmarkSummary(pageText);
    entry.computedSpineIndex = currentSpineIndex;
    entry.computedChapterPageCount = pageCount;
    entry.computedChapterProgress = currentPage;
    const std::optional<uint32_t> offset =
        currentPageVisibleOffset.has_value() ? currentPageVisibleOffset
        : (currentPage >= 0 && currentPage < section->pageCount)
            ? section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage))
            : std::nullopt;
    if (offset.has_value()) {
      entry.visibleTextOffset = *offset;
      entry.hasVisibleTextOffset = true;
    }
    cachedBookmarks.insert(cachedBookmarks.begin(), entry);
    bookmarkRemoved = false;
    currentPageBookmarked = true;
  }

  if (!BookmarkFile::save(epub->getPath(), cachedBookmarks)) {
    LOG_ERR("ERS", "Failed to save bookmarks");
  }
  requestUpdate();
}

void EpubReaderActivity::toggleBookmarkWithMessage() {
  addBookmark();
  showBookmarkMessage = true;
  bookmarkMessageTime = bobo::time::millis();
  requestUpdate();
}

void EpubReaderActivity::updateBookmarkFlag() {
  if (!section || cachedBookmarks.empty()) {
    currentPageBookmarked = false;
    return;
  }
  const int pageCount = section->estimatedTotalPages();
  const ProgressRange pageRange = getPageProgressRange(epub, currentSpineIndex, section->currentPage, pageCount);
  currentPageBookmarked = std::any_of(cachedBookmarks.begin(), cachedBookmarks.end(), [&](const BookmarkEntry& b) {
    return bookmarkMatchesProgress(b, currentSpineIndex, section->currentPage, pageCount, pageRange);
  });
}
