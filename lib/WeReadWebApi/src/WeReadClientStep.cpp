#include "WeReadClient.h"
#include <bobo/time.h>
#include <bobo/sys.h>
#ifdef ENABLE_CHINESE_VERSION
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>

#include <algorithm>
#include <cstring>
#include <string>

#include "WeReadArchiveManifest.h"
#include "WeReadClientInternal.h"

namespace WeReadClient {
namespace {

constexpr unsigned long kLoginTimeoutMs = 240000;
constexpr unsigned long kLoginPollMs = 2000;

}  // namespace

Operation::Event Operation::step(const WeReadStore::WorkCallback callback, void* const callbackContext) {
  if (!active()) return Event::None;
  if (cancelRequested_) return cancelNow();
  if ((requestAttempt_ > 0 || phase_ == Phase::VerifyProgress) && nextActionAt_ != 0 &&
      static_cast<long>(bobo::time::millis() - nextActionAt_) < 0) {
    return Event::None;
  }

  switch (phase_) {
    case Phase::Idle:
    case Phase::Complete:
    case Phase::Cancelled:
    case Phase::Failed:
    case Phase::AwaitChapterRange:
      return Event::None;

    case Phase::LoginUid: {
      const Error error = fetchLoginUid();
      if (error != Error::Ok) return handleRequestError(error, Phase::LoginUid);
      requestAttempt_ = 0;
      loginStartedAt_ = bobo::time::millis();
      nextActionAt_ = loginStartedAt_ + kLoginPollMs;
      phase_ = Phase::LoginPollWait;
      return Event::QrReady;
    }

    case Phase::LoginPollWait:
      if (bobo::time::millis() - loginStartedAt_ >= kLoginTimeoutMs) return fail(Error::LoginFailed);
      if (static_cast<long>(bobo::time::millis() - nextActionAt_) < 0) return Event::None;
      phase_ = Phase::LoginPoll;
      return Event::None;

    case Phase::LoginPoll: {
      const Error error = pollLogin();
      if (error != Error::Ok && error != Error::Network) return fail(error);
      if (error == Error::Network || !loginConfirmed_) {
        nextActionAt_ = bobo::time::millis() + kLoginPollMs;
        phase_ = Phase::LoginPollWait;
        return Event::None;
      }
      requestAttempt_ = 0;
      phase_ = resumePhase_;
      return Event::Authenticated;
    }

    case Phase::Renew: {
      const Error error = renewSession();
      if (error == Error::Ok) {
        requestAttempt_ = 0;
        nextActionAt_ = 0;
        phase_ = resumePhase_;
        return Event::None;
      }
      if (error == Error::Network) return handleRequestError(error, Phase::Renew);
      if (error == Error::SdCard) return fail(error);
      if (kind_ == Kind::ProgressSync || loginRecoveryAttempted_) return fail(Error::SessionExpired);
      loginRecoveryAttempted_ = true;
      startLogin(resumePhase_);
      return Event::None;
    }

    case Phase::SyncShelf: {
      const Error error = syncShelfOnce();
      if (error != Error::Ok) return handleRequestError(error, Phase::SyncShelf);
      requestSucceeded();
      phase_ = Phase::OrganizeShelf;
      return Event::None;
    }

    case Phase::OrganizeShelf: {
      const Error error = organizeShelfOnce();
      if (error != Error::Ok) return fail(error);
      if (indexFile_.isOpen()) indexFile_.close();
      if (!WeReadStore::openShelf(indexFile_, workCount_)) return fail(Error::SdCard);
      workCount_ = shelfCoverWorkCount(shelfCoverScope_, workCount_);
      if (workCount_ == 0) {
        indexFile_.close();
        return completeJob();
      }
      beginShelfCoverPass(ProgressStage::Preparing);
      return Event::None;
    }

    case Phase::ShelfCovers:
      return stepShelfCovers();

    case Phase::PrepareDetail: {
      bookDir_ = WeReadStore::bookDirectory(book_.bookId);
      if (!WeReadStore::ensureRoot() || !bobo::storage::ensureDirectoryExists(bookDir_.c_str())) return fail(Error::SdCard);
      WeReadStore::BookDetailHeader cached;
      bobo::storage::File detail;
      if (WeReadStore::openBookDetail(bookDir_, cached, detail)) {
        std::string coverSource;
        const WeReadProtocol::ImageType sourceType = findCoverSource(bookDir_, coverSource);
        const CoverCacheAction action =
            coverCacheAction(bobo::storage::exists(WeReadStore::coverPath(bookDir_).c_str()),
                             sourceType != WeReadProtocol::ImageType::None, cached.coverUrl[0]);
        switch (action) {
          case CoverCacheAction::Complete:
            return completeJob();
          case CoverCacheAction::ConvertSource:
            coverType_ = sourceType;
            phase_ = Phase::ConvertCover;
            return detailCompletionEvent(true);
          case CoverCacheAction::FetchSource:
            coverType_ = selectCoverUrl(cached.coverUrl, "", url_, sizeof(url_));
            if (!url_[0]) {
              phase_ = Phase::Complete;
              return Event::Complete;
            }
            requestAttempt_ = 0;
            phase_ = Phase::FetchCover;
            return detailCompletionEvent(true);
        }
      }
      phase_ = Phase::FetchDetail;
      return Event::None;
    }

    case Phase::FetchDetail: {
      const Error error = fetchDetailOnce();
      if (error != Error::Ok) return handleRequestError(error, Phase::FetchDetail);
      requestSucceeded();
      if (!url_[0] || coverType_ == WeReadProtocol::ImageType::None) return completeJob();
      phase_ = Phase::FetchCover;
      return detailCompletionEvent(true);
    }

    case Phase::PrepareBrowseCache:
      if (!WeReadBrowse::beginCache(book_.bookId, session_.vid, browseManifest_)) return fail(Error::SdCard);
      browseCacheActive_ = true;
      phase_ = Phase::FetchBrowse;
      return Event::None;

    case Phase::FetchBrowse:
      // The active reader uses the chapter/community Skill API cache.
      return fail(Error::Unavailable);

    case Phase::FetchCover: {
      CoverWorkResult result;
      const Error error = fetchCoverSource(result);
      if (error == Error::Cancelled) return cancelNow();
      if (error != Error::Ok) return fail(error);
      switch (result) {
        case CoverWorkResult::Pending:
          return Event::None;
        case CoverWorkResult::Complete:
          phase_ = Phase::ConvertCover;
          return Event::None;
        case CoverWorkResult::Skipped:
          logMemory("cover skipped");
          return completeJob();
      }
      return fail(Error::Protocol);
    }

    case Phase::ConvertCover: {
      bookSession_.reset();
      logMemory("cover convert start");
      bool converted = false;
      const Error error = convertCoverSource(converted);
      if (error != Error::Ok) return fail(error);
      logMemory(converted ? "cover convert complete" : "cover convert skipped");
      return completeJob();
    }

    case Phase::PrepareDownload: {
      Operation* expected = nullptr;
      if (!contentOwner.compare_exchange_strong(expected, this) && expected != this) return Event::None;
      if (!preparePaths()) return fail(Error::SdCard);
      LOG_INF("WR", "download cache mode: refresh=%u", static_cast<unsigned>(bobo::storage::exists(outputPath_.c_str())));
      bobo::storage::File cachedToc;
      uint32_t cachedCount = 0;
      if ((options_.chapterScope == DownloadOptions::ChapterScope::OnlineRead ||
           options_.chapterScope == DownloadOptions::ChapterScope::StreamOnly) &&
          WeReadStore::openToc(tocPath_, cachedToc, cachedCount) && cachedCount > 0) {
        phase_ = (options_.chapterScope == DownloadOptions::ChapterScope::OnlineRead &&
                  strncmp(book_.bookId, "MP_WXS_", 7) != 0)
                     ? Phase::FetchProgress
                     : Phase::OpenToc;
        return Event::None;
      }
      phase_ = Phase::FetchToc;
      return Event::None;
    }

    case Phase::FetchToc: {
      const Error error = fetchTocOnce();
      if (error != Error::Ok) return handleRequestError(error, Phase::FetchToc);
      requestSucceeded();
      phase_ = (kind_ == Kind::ProgressSync || (kind_ == Kind::Download && strncmp(book_.bookId, "MP_WXS_", 7) != 0))
                   ? Phase::FetchProgress
                   : Phase::OpenToc;
      return Event::None;
    }

    case Phase::PrepareProgressSync: {
      bookDir_ = WeReadStore::bookDirectory(book_.bookId);
      tocPath_ = WeReadStore::tocPath(book_.bookId);
      if (!WeReadStore::ensureRoot() || !bobo::storage::ensureDirectoryExists(bookDir_.c_str())) return fail(Error::SdCard);
      bobo::storage::File toc;
      uint32_t count = 0;
      phase_ = WeReadStore::openToc(tocPath_, toc, count) && count > 0 ? Phase::FetchProgress : Phase::FetchToc;
      return Event::None;
    }

    case Phase::FetchProgress: {
      const Error error = fetchProgressOnce();
      if (kind_ == Kind::Download) {
        if (error == Error::Ok) {
          initialProgressFraction_ = normalizedRemoteProgress();
          initialProgressValid_ = true;
          requestSucceeded();
          LOG_INF("WR", "prefetched initial progress: %.4f", initialProgressFraction_);
        } else {
          LOG_INF("WR", "initial progress prefetch skipped: error=%u", static_cast<unsigned>(error));
        }
        phase_ = Phase::OpenToc;
        return Event::None;
      }
      if (error != Error::Ok) return handleRequestError(error, Phase::FetchProgress);
      requestSucceeded();
      phase_ = Phase::DecideProgress;
      return Event::None;
    }

    case Phase::DecideProgress: {
      const Error error = decideProgress();
      if (error != Error::Ok) return fail(error);
      if (progressSyncResult_.outcome != ProgressSyncOutcome::Pending) {
        bookSession_.reset();
        return completeJob();
      }
      phase_ = Phase::SendProgressReport;
      return Event::None;
    }

    case Phase::SendProgressReport: {
      const Error error = sendProgressOnce();
      if (error != Error::Ok) return handleRequestError(error, Phase::SendProgressReport);
      requestSucceeded();
      progressVerifyAttempts_ = 0;
      nextActionAt_ = bobo::time::millis() + kNetworkRetryBaseMs;
      phase_ = Phase::VerifyProgress;
      return Event::None;
    }

    case Phase::VerifyProgress: {
      const Error error = fetchProgressOnce();
      if (error != Error::Ok) return handleRequestError(error, Phase::VerifyProgress);
      requestSucceeded();
      ++progressVerifyAttempts_;
      progressSyncResult_.remote.percent = normalizedRemoteProgress() * 100.0f;
      const bool samePosition = sameRemotePosition();
      const ProgressSyncOutcome outcome =
          samePosition ? ProgressSyncOutcome::LocalUploaded : ProgressSyncOutcome::Pending;
      LOG_INF("WR", "progress verify: attempt=%u same=%u time=%u sameApp=0 outcome=%u",
              static_cast<unsigned>(progressVerifyAttempts_), static_cast<unsigned>(samePosition),
              static_cast<unsigned>(progressSyncResult_.remote.updateTime), static_cast<unsigned>(outcome));
      if (!samePosition) {
        if (progressVerifyAttempts_ < kMaxRequestAttempts) {
          nextActionAt_ = bobo::time::millis() + kNetworkRetryBaseMs;
          return Event::None;
        }
        return fail(Error::Unavailable);
      }
      progressSyncResult_.outcome = outcome;
      bookSession_.reset();
      return completeJob();
    }

    case Phase::OpenToc:
      guardBookSession("toc");
      if (indexFile_.isOpen()) indexFile_.close();
      if (!WeReadStore::openToc(tocPath_, indexFile_, chapterCount_) || chapterCount_ == 0) {
        return fail(Error::Protocol);
      }
      switch (options_.chapterScope) {
        case DownloadOptions::ChapterScope::WholeBook:
        case DownloadOptions::ChapterScope::SelectRange:
          firstChapterIndex_ = 0;
          lastChapterIndex_ = chapterCount_ - 1;
          break;
        case DownloadOptions::ChapterScope::StreamOnly:
          firstChapterIndex_ = std::min(firstChapterIndex_, chapterCount_ - 1);
          lastChapterIndex_ = std::min(lastChapterIndex_, chapterCount_ - 1);
          if (firstChapterIndex_ > lastChapterIndex_) firstChapterIndex_ = lastChapterIndex_;
          break;
        case DownloadOptions::ChapterScope::OnlineRead: {
          uint32_t startChapter = 0;
          WeReadStore::TocRecord currentChapter;
          uint32_t currentOffset = 0;
          if (!WeReadStore::findTocIndex(tocPath_, progressSyncResult_.remote.chapterUid, startChapter) &&
              WeReadStore::mapFractionToChapter(tocPath_, initialProgressValid_ ? initialProgressFraction_ : 0.0f,
                                                currentChapter, currentOffset)) {
            WeReadStore::findTocIndex(tocPath_, currentChapter.chapterUid, startChapter);
          }
          if (!initialProgressValid_) {
            for (uint32_t i = 0; i < std::min<uint32_t>(chapterCount_, 12); ++i) {
              if (WeReadStore::readTocRecord(indexFile_, i, currentChapter) && currentChapter.wordCount >= 200) {
                startChapter = i;
                break;
              }
            }
          }
          if (startChapter >= chapterCount_) startChapter = 0;
          firstChapterIndex_ = startChapter;
          lastChapterIndex_ = startChapter;
          break;
        }
      }
      chapterIndex_ = firstChapterIndex_;
      progressStage_ = ProgressStage::Chapters;
      progressCompleted_ = 0;
      progressTotal_ = chapterRangeCount(firstChapterIndex_, lastChapterIndex_, chapterCount_);
      logMemory("toc parsed");
      if (options_.chapterScope == DownloadOptions::ChapterScope::SelectRange) {
        bookSession_.reset();
        phase_ = Phase::AwaitChapterRange;
        return Event::ChapterRangeReady;
      }
      beginBatchDownload();
      return Event::None;

    case Phase::FetchBatch: {
      const Error error = fetchBatchOnce();
      if (batchRetryReady_) {
        batchRetryReady_ = false;
        bookSession_.reset();
        nextActionAt_ = bobo::time::millis() + 100;
        return Event::None;
      }
      if (error != Error::Ok) return handleRequestError(error, Phase::FetchBatch);
      requestSucceeded();
      phase_ = Phase::ExtractBatch;
      return Event::None;
    }

    case Phase::ExtractBatch:
      if (bobo::sys::free_heap() < 80 * 1024 || bobo::sys::max_alloc_heap() < sizeof(WeReadArchive::Manifest) + 20 * 1024)
        bookSession_.reset();
      guardBookSession("extract batch");
      return extractBatchOnce();

    case Phase::PrepareImages: {
      bookSession_.reset();
      // In-book images are fetched for every native download; imagePolicy only
      // decides packaging. Without this, chapters pointing at the CDN show no images.
      for (uint32_t chapter = firstChapterIndex_; chapter <= lastChapterIndex_; ++chapter) {
        if (!indexNativeChapterImages(bookDir_, chapter, ioBuffer_, sizeof(ioBuffer_))) return fail(Error::SdCard);
        if (callback) callback(callbackContext);
      }
      const Error error = prepareImageWork(callback, callbackContext);
      if (error != Error::Ok) return fail(error);
      if (workCount_ == 0 || workCached_ == workCount_) {
        indexFile_.close();
        return finishImagePhase();
      }
      phase_ = Phase::DownloadImages;
      return Event::None;
    }

    case Phase::DownloadImages:
      return downloadNextImage();

    case Phase::PackageBook: {
      bookSession_.reset();
      logMemory("package start");
      const unsigned long packageStartedAt = bobo::time::millis();
      const Error error = packageBook(book_, bookDir_, tocPath_, chapterCount_, ioBuffer_, sizeof(ioBuffer_),
                                      finalPartPath_, callback, callbackContext);
      logMemory("package end");
      if (error != Error::Ok) return fail(error);
      WeReadStore::BookOptions previousOptions;
      const bool hadPreviousOptions = WeReadStore::loadBookOptions(bookDir_, previousOptions);
      WeReadStore::BookOptions savedOptions;
      savedOptions.imagePolicy = options_.imagePolicy;
      savedOptions.reserved |= 3;
      if (!WeReadStore::saveBookOptions(bookDir_, savedOptions)) return fail(Error::SdCard);
      if (!WeReadStore::atomicReplace(finalPartPath_, outputPath_)) {
        if (hadPreviousOptions) {
          WeReadStore::saveBookOptions(bookDir_, previousOptions);
        } else {
          removeIfExists(WeReadStore::optionsPath(bookDir_));
        }
        return fail(Error::SdCard);
      }
      if (!WeReadStore::saveBookPathMapping(book_.bookId, outputPath_)) return fail(Error::SdCard);
      const std::string cache = epubCachePath(outputPath_);
      bobo::storage::removeDir((cache + "/sections").c_str());
      bobo::storage::removeDir((cache + "/html").c_str());
      bobo::storage::remove((cache + "/book.bin").c_str());
      bobo::storage::File packaged;
      const uint64_t packageBytes = bobo::storage::openFileForRead("WR", outputPath_, packaged) ? packaged.fileSize64() : 0;
      LOG_INF("WR", "package complete: ms=%lu bytes=%llu images=%s", bobo::time::millis() - packageStartedAt,
              static_cast<unsigned long long>(packageBytes),
              options_.imagePolicy == WeReadStore::ImagePolicy::Embed ? "embed" : "exclude");
      if (options_.chapterScope == DownloadOptions::ChapterScope::WholeBook &&
          !WeReadStore::markBookComplete(book_.bookId, chapterCount_))
        return fail(Error::Integrity);
      cleanupTransient(bookDir_, "");
      persistInitialProgress();
      releaseContent();
      logDownloadMetrics("complete");
      return completeJob();
    }
  }
  return fail(Error::Protocol);
}

}  // namespace WeReadClient

#endif
