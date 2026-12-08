#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadStore.h>
#include <WeReadXhtmlCodec.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <variant>

#include "CrossPointSettings.h"
#include "EpubReaderActivity.h"
#include "MappedInputManager.h"
#include "WeReadStreamer.h"
#include "activities/weread/WeReadCommunityActivity.h"
#include "activities/weread/WifiConfirmActivity.h"
#include "components/UITheme.h"
#include "reading/ChoiceActivity.h"
#include <bobo/time.h>
namespace {
// How long 已同步到云端进度 stays over the page a cloud jump landed on.
constexpr unsigned long kCloudBannerMs = 2500;
constexpr unsigned long kProgressPollMs = 500;
}  // namespace

void EpubReaderActivity::requestMissingChapter(bool approved) {
  const int chapter = missingChapter_.load();
  if (chapter < 0) return;
  requestedMissing_ = chapter;
  if (!approved && SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE) {
    missingState_.store(2);
    auto confirm = makeUniqueNoThrow<WifiConfirmActivity>(renderer, mappedInput);
    if (confirm)
      startActivityForResult(std::move(confirm), [this](const ActivityResult& result) {
        if (!result.isCancelled)
          requestMissingChapter(true);
        else {
          missingState_.store(2);
          requestUpdate();
        }
      });
    return;
  }
  missingState_.store(1);
  WeReadStreamer::start(highlights_.bookId().c_str(), chapter, epub->getSpineItemsCount(),
                        SETTINGS.wereadNetworkMode != CrossPointSettings::WEREAD_NETWORK_ONLINE);
  requestUpdate();
}

// Runs from loop() once the epub is known to be open.
bool EpubReaderActivity::handleMissingChapter() {
  pollProgressSync();
  const int chapter = missingChapter_.load();
  if (chapter < 0) return false;
  if (WeReadStreamer::isChapterAvailable(highlights_.bookId().c_str(), chapter)) {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) return true;
    resetSection();
    const std::string base = epub->getCachePath();
    bobo::storage::remove((base + "/sections/" + std::to_string(chapter) + ".bin").c_str());
    bobo::storage::remove((base + "/html/" + std::to_string(chapter) + ".html").c_str());
    missingChapter_.store(-1);
    requestedMissing_ = -1;
    missingState_.store(0);
    requestUpdate();
    return true;
  }
  if (requestedMissing_ != chapter) requestMissingChapter();
  if (WeReadStreamer::chapterFailed(highlights_.bookId().c_str(), chapter) && missingState_.load() == 1) {
    // 4: WeRead does not let this account read the chapter (paid, members); 3: try again.
    missingState_.store(WeReadStreamer::chapterNeedsPurchase(highlights_.bookId().c_str(), chapter) ? 4 : 3);
    requestUpdate();
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    leaveBook();
    return true;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    if (x < renderer.getScreenWidth() / 3 && chapter > 0) {
      RenderLock lock(RenderLock::Mode::Try);
      if (lock.ownsLock()) {
        --currentSpineIndex;
        nextPageNumber = -1;
        resetSection();
        missingChapter_.store(-1);
        requestedMissing_ = -1;
        requestUpdate();
      }
    } else if (missingState_.load() != 1)
      requestMissingChapter();
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) && missingState_.load() != 1)
    requestMissingChapter();
  return true;
}

void EpubReaderActivity::pollProgressSync() {
  if (!progressSync_ || !epub) return;
  // The banner goes over the landed page once it is drawn, and the page is
  // redrawn without it a moment later.
  if (cloudBannerPending_ && lastRenderCompleteMs > cloudJumpAt_ && overlay == Overlay::None && section) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock()) {
      GUI.drawPopup(renderer, tr(STR_READ3_CLOUD_SYNCED));
      cloudBannerPending_ = false;
      cloudBannerAt_ = bobo::time::millis();
    }
  }
  if (cloudBannerAt_ && bobo::time::millis() - cloudBannerAt_ >= kCloudBannerMs) {
    cloudBannerAt_ = 0;
    requestUpdate();
  }
  if (progressPromptOpen_ || overlay != Overlay::None || bobo::time::millis() - progressPollAt_ < kProgressPollMs) return;
  progressPollAt_ = bobo::time::millis();
  const auto offer = progressSync_->poll(*epub);
  if (offer.kind == reading::OfferKind::Jump) {
    LOG_INF("ERS", "Cloud position: spine %d", offer.target.spine);
    applyProgressTarget(offer.target);
    progressSync_->resolve(true);
    cloudJumpAt_ = bobo::time::millis();
    cloudBannerPending_ = true;
    requestUpdate();
  } else if (offer.kind == reading::OfferKind::Ask) {
    askProgressOffer(offer);
  }
}

void EpubReaderActivity::applyProgressTarget(const reading::ReaderTarget& target) {
  if (!epub || epub->getSpineItemsCount() <= 0) return;
  RenderLock lock;
  clearDeferredReposition();
  pendingAnchor.clear();
  pendingPageJump.reset();
  pendingOffsetJump.reset();
  pendingPercentJump = false;
  currentSpineIndex = std::clamp(target.spine, 0, epub->getSpineItemsCount() - 1);
  cachedSpineIndex = currentSpineIndex;
  nextPageNumber = 0;
  if (target.visibleOffset.has_value()) {
    pendingOffsetJump = target.visibleOffset;
  } else if (target.chapterFraction > 0.0f) {
    pendingPercentJump = true;
    pendingSpineProgress = target.chapterFraction;
  }
  missingChapter_.store(-1);
  requestedMissing_ = -1;
  missingState_.store(0);
  resetSection();
}

void EpubReaderActivity::askProgressOffer(const reading::ProgressOffer& offer) {
  char message[128];
  snprintf(message, sizeof(message), tr(STR_READ3_CLOUD_ASK_FMT), offer.chapterNumber, offer.percent);
  std::vector<std::string> options;
  options.reserve(2);
  options.emplace_back(tr(STR_READ3_CLOUD_JUMP));
  options.emplace_back(tr(STR_READ3_CLOUD_STAY));
  auto prompt = makeUniqueNoThrow<ChoiceActivity>(renderer, mappedInput, tr(STR_READ3_CLOUD_TITLE), message,
                                                  std::move(options), 0);
  if (!prompt) {
    LOG_ERR("ERS", "OOM: cloud progress prompt");
    return;
  }
  progressPromptOpen_ = true;
  turnBackpressure_.clear();
  const reading::ReaderTarget target = offer.target;
  startActivityForResult(std::move(prompt), [this, target](const ActivityResult& result) {
    progressPromptOpen_ = false;
    if (!progressSync_) return;
    // Dismissing keeps reading here, as 留在这里 does.
    const bool jump = !result.isCancelled && std::holds_alternative<MenuResult>(result.data) &&
                      std::get<MenuResult>(result.data).action == 0;
    if (jump) {
      applyProgressTarget(target);
      cloudJumpAt_ = bobo::time::millis();
      cloudBannerPending_ = true;
    }
    progressSync_->resolve(jump);
    requestUpdate();
  });
}

void EpubReaderActivity::openCommunity(const WeReadCommunity::Highlight* highlight, const bool myNotes) {
  if (highlights_.bookId().empty()) return;
  auto community = makeUniqueNoThrow<WeReadCommunityActivity>(
      renderer, mappedInput, highlights_.bookId(), myNotes ? WeReadCommunity::kMyNotes : highlights_.chapter(),
      highlight);
  if (!community) {
    LOG_ERR("ERS", "OOM: community screen");
    return;
  }
  turnBackpressure_.clear();
  overlay = Overlay::None;
  discardOverlayPage();
  startActivityForResult(std::move(community), [this](const ActivityResult& result) {
    if (!result.isCancelled && std::holds_alternative<HighlightLocationResult>(result.data)) {
      applyHighlightLocation(std::get<HighlightLocationResult>(result.data));
    }
    requestUpdate();
  });
}

int EpubReaderActivity::chapterSelectionSpine(int spine) const {
  if (highlights_.bookId().empty()) return spine;
  const auto dir = WeReadStore::bookDirectory(highlights_.bookId().c_str());
  if (!WeReadStore::legacyPackagedBook(dir)) return spine;
  uint32_t index = 0, count = 0;
  bobo::storage::File toc;
  auto rec = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!rec || !WeReadStore::parseGeneratedChapterHref(epub->getSpineItem(spine).href, index) ||
      !WeReadStore::openToc(WeReadStore::tocPath(highlights_.bookId().c_str()), toc, count) ||
      !WeReadStore::readTocRecord(toc, index, *rec))
    return spine;
  for (int s = 0; s < epub->getSpineItemsCount(); ++s) {
    uint32_t fileIndex = 0;
    if (WeReadStore::parseGeneratedChapterHref(epub->getSpineItem(s).href, fileIndex) && fileIndex == rec->chapterIdx)
      return s;
  }
  return spine;
}

void EpubReaderActivity::applyHighlightLocation(const HighlightLocationResult& location) {
  if (highlights_.bookId().empty()) return;
  const std::string bookDir = WeReadStore::bookDirectory(highlights_.bookId().c_str());
  bobo::storage::File toc;
  uint32_t count = 0;
  auto record = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!record || !WeReadStore::openToc(WeReadStore::tocPath(highlights_.bookId().c_str()), toc, count)) return;
  for (uint32_t i = 0; i < count; ++i) {
    if (!WeReadStore::readTocRecord(toc, i, *record) || strtoul(record->chapterUid, nullptr, 10) != location.chapterUid)
      continue;
    const uint32_t targetIndex = WeReadStore::legacyPackagedBook(bookDir) ? record->chapterIdx : i;
    for (int spine = 0; spine < epub->getSpineItemsCount(); ++spine) {
      const auto item = epub->getSpineItem(spine);
      uint32_t index = 0;
      if (!WeReadStore::parseGeneratedChapterHref(item.href, index) || index != targetIndex) continue;
      navigateToHref(item.href, true);
      pendingHighlightQuote_ = location.quote;
      uint32_t visible = 0;
      if (WeReadXhtmlCodec::nativeToVisibleOffset(
              WeReadStore::nativeSourceChapterPath(bookDir, WeReadStore::sourceChapterIndex(bookDir, i, *record)),
              location.nativeStart, visible))
        pendingOffsetJump = visible;
      break;
    }
    return;
  }
}
