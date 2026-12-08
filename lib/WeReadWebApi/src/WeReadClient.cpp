#include "WeReadClient.h"
#include <bobo/time.h>
#include <bobo/os.h>
#include <bobo/sys.h>
#ifdef ENABLE_CHINESE_VERSION
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#include "WeReadClientInternal.h"

namespace WeReadClient {
namespace {

// Decode/package reuse Operation::ioBuffer_; keep wider headroom for SD
// internals and the event-driven progress render.
constexpr size_t kBookSessionMinFreeHeap = 20 * 1024;
constexpr size_t kBookSessionMinLargestBlock = 8 * 1024;

bool isSafeProtocolToken(const char* value) {
  if (!value || !value[0]) return false;
  for (const auto* p = reinterpret_cast<const uint8_t*>(value); *p; ++p) {
    if (!std::isalnum(*p) && *p != '-' && *p != '_') return false;
  }
  return true;
}

}  // namespace

Operation::~Operation() { releaseContent(); }
void Operation::releaseContent() {
  Operation* expected = this;
  contentOwner.compare_exchange_strong(expected, nullptr);
}

bool Operation::active() const {
  return phase_ != Phase::Idle && phase_ != Phase::Complete && phase_ != Phase::Cancelled && phase_ != Phase::Failed;
}

void Operation::abortBrowseCache() {
  if (kind_ != Kind::Browse || !browseCacheActive_) return;
  WeReadBrowse::abortCache(book_.bookId, browseManifest_.activeSlot);
  browseCacheActive_ = false;
}

void Operation::reset() {
  bookSession_.reset();
  abortBrowseCache();
  if (kind_ == Kind::Download && active() && !bookDir_.empty()) {
    cleanupTransient(bookDir_, finalPartPath_);
  }
  if ((kind_ == Kind::Detail || kind_ == Kind::Sync) && !bookDir_.empty()) cleanupDetailTransient(bookDir_);
  if (indexFile_.isOpen()) indexFile_.close();
  releaseContent();
  phase_ = Phase::Idle;
  resumePhase_ = Phase::Idle;
  kind_ = Kind::Sync;
  shelfCoverScope_ = ShelfCoverScope::None;
  error_ = Error::Ok;
  progressStage_ = ProgressStage::Chapters;
  options_ = {};
  progressSyncInput_ = {};
  progressSyncMode_ = ProgressSyncMode::Compare;
  progressSyncResult_ = {};
  session_.clear();
  book_ = {};
  chapter_ = {};
  chapterCount_ = 0;
  firstChapterIndex_ = 0;
  lastChapterIndex_ = 0;
  chapterIndex_ = 0;
  progressCompleted_ = 0;
  progressTotal_ = 0;
  progressChapterOffset_ = 0;
  workCount_ = 0;
  workCursor_ = 0;
  workCompleted_ = 0;
  workCached_ = 0;
  workSkipped_ = 0;
  imageRedirects_ = 0;
  imageFilesCreated_ = 0;
  imageBytes_ = 0;
  requestAttempt_ = 0;
  progressVerifyAttempts_ = 0;
  versionRecoveryAttempts_ = 0;
  nativeTextFormat_ = batchRetryReady_ = false;
  batchCached_ = false;
  coverAttempts_ = 0;
  coverRedirects_ = 0;
  coverState_ = WeReadStore::ImageWorkState::Pending;
  cancelRequested_ = false;
  renewalAttempted_ = false;
  loginRecoveryAttempted_ = false;
  loginConfirmed_ = false;
  loginStartedAt_ = 0;
  nextActionAt_ = 0;
  workStartedAt_ = 0;
  downloadStartedAt_ = 0;
  responseStatus_ = 0;
  previousVid_[0] = '\0';
  loginUid_[0] = '\0';
  initialProgressFraction_ = 0.0f;
  initialProgressValid_ = false;
  browseManifest_ = {};
  browseCacheActive_ = false;
  imageHost_[0] = '\0';
  coverType_ = WeReadProtocol::ImageType::None;
  // Shelf sync and download are separate jobs on the same account.
  // startLogin() clears runtime cookies before an account can change.
  url_[0] = '\0';
  bookDir_.clear();
  tocPath_.clear();
  outputPath_.clear();
  finalPartPath_.clear();
  if (shelfCoverUrl_) shelfCoverUrl_[0] = '\0';
}

bool Operation::failBegin(const Error error) {
  error_ = error;
  phase_ = Phase::Failed;
  return false;
}

void Operation::enterOrLogin(const Phase first) {
  if (session_.valid()) {
    phase_ = first;
  } else {
    startLogin(first);
  }
}

bool Operation::begin(const Kind kind, const WeReadStore::ShelfRecord* book, const DownloadOptions options,
                      const ShelfCoverScope shelfCoverScope) {
  reset();
  Phase first = Phase::SyncShelf;
  switch (kind) {
    case Kind::Sync:
      break;
    case Kind::Detail:
      first = Phase::PrepareDetail;
      break;
    case Kind::Download:
      first = Phase::PrepareDownload;
      break;
    case Kind::ProgressSync:
    case Kind::Browse:
      return failBegin(Error::Protocol);
  }
  kind_ = kind;
  shelfCoverScope_ = shelfCoverScope;
  if (kind != Kind::Sync) {
    if (!book || !isSafeProtocolToken(book->bookId)) return failBegin(Error::Protocol);
    if (kind == Kind::Download) {
      switch (options.imagePolicy) {
        case WeReadStore::ImagePolicy::Embed:
        case WeReadStore::ImagePolicy::Exclude:
          break;
        default:
          return failBegin(Error::Protocol);
      }
      options_ = options;
    }
    if (!memchr(book->coverUrl, '\0', sizeof(book->coverUrl))) return failBegin(Error::Protocol);
    book_ = WeReadStore::bookRecord(*book);
    if (kind == Kind::Detail && book->coverUrl[0]) {
      if (!shelfCoverUrl_) {
        shelfCoverUrl_ = makeUniqueNoThrow<char[]>(kUrlSize);
        if (!shelfCoverUrl_) {
          LOG_ERR("WR", "OOM: %u-byte shelf cover URL", static_cast<unsigned>(kUrlSize));
          return failBegin(Error::OutOfMemory);
        }
      }
      memcpy(shelfCoverUrl_.get(), book->coverUrl, strlen(book->coverUrl) + 1);
    }
  }
  WeReadStore::loadSession(session_);
  enterOrLogin(first);
  logMemory("job start");
  return true;
}

bool Operation::beginLogin() {
  if (!begin(Kind::Sync)) return false;
  startLogin(Phase::SyncShelf);
  return true;
}

bool Operation::beginStream(const char* bookId, const uint32_t firstChapter, const uint32_t lastChapter) {
  reset();
  if (!isSafeProtocolToken(bookId)) return failBegin(Error::Protocol);
  kind_ = Kind::Download;
  options_.imagePolicy = WeReadStore::ImagePolicy::Exclude;
  options_.chapterScope = DownloadOptions::ChapterScope::StreamOnly;

  strncpy(book_.bookId, bookId, sizeof(book_.bookId) - 1);

  bobo::storage::File shelf;
  uint32_t count = 0;
  if (WeReadStore::openShelf(shelf, count)) {
    WeReadStore::ShelfRecord record;
    for (uint32_t i = 0; i < count; ++i) {
      if (WeReadStore::readShelfRecord(shelf, i, record) && strcmp(record.bookId, bookId) == 0) {
        book_ = WeReadStore::bookRecord(record);
        break;
      }
    }
  }

  firstChapterIndex_ = firstChapter;
  lastChapterIndex_ = lastChapter;
  chapterIndex_ = firstChapter;
  progressTotal_ = (lastChapter >= firstChapter) ? (lastChapter - firstChapter + 1) : 0;

  WeReadStore::loadSession(session_);
  enterOrLogin(Phase::PrepareDownload);
  logMemory("stream job start");
  return true;
}

bool Operation::beginBrowseCache(const WeReadStore::BookRecord& book) {
  reset();
  if (!isSafeProtocolToken(book.bookId)) return failBegin(Error::Protocol);
  kind_ = Kind::Browse;
  book_ = book;
  WeReadStore::loadSession(session_);
  enterOrLogin(Phase::PrepareBrowseCache);
  logMemory("browse start");
  return true;
}

bool Operation::beginProgressSync(const char* bookId, ProgressSyncInput input, const ProgressSyncMode mode) {
  reset();
  if (!isSafeProtocolToken(bookId) || !std::isfinite(input.localFraction)) return failBegin(Error::Protocol);
  kind_ = Kind::ProgressSync;
  strncpy(book_.bookId, bookId, sizeof(book_.bookId) - 1);
  progressSyncInput_ = input;
  progressSyncMode_ = mode;
  progressSyncInput_.localFraction = std::max(0.0f, std::min(1.0f, input.localFraction));
  WeReadStore::loadSession(session_);
  if (!session_.valid()) return failBegin(Error::SessionExpired);
  phase_ = Phase::PrepareProgressSync;
  logMemory("progress sync start");
  return true;
}

void Operation::beginBatchDownload() {
  startDownloadMetrics();
  batchIndex_ = 0;
  phase_ = Phase::FetchBatch;
}

bool Operation::setChapterRange(const uint32_t first, const uint32_t last) {
  if (phase_ != Phase::AwaitChapterRange || !validChapterRange(first, last, chapterCount_)) return false;
  firstChapterIndex_ = first;
  lastChapterIndex_ = last;
  chapterIndex_ = first;
  progressCompleted_ = 0;
  progressTotal_ = chapterRangeCount(first, last, chapterCount_);
  beginBatchDownload();
  return true;
}

bool Operation::readChapter(const uint32_t index, WeReadStore::TocRecord& record) {
  return phase_ == Phase::AwaitChapterRange && index < chapterCount_ && indexFile_.isOpen() &&
         WeReadStore::readTocRecord(indexFile_, index, record);
}

void Operation::cancel() {
  if (active()) cancelRequested_ = true;
}

Operation::Event Operation::cancelNow() {
  bookSession_.reset();
  abortBrowseCache();
  if (indexFile_.isOpen()) indexFile_.close();
  if (kind_ == Kind::Download && !bookDir_.empty()) {
    cleanupTransient(bookDir_, finalPartPath_);
  }
  if ((kind_ == Kind::Detail || kind_ == Kind::Sync) && !bookDir_.empty()) cleanupDetailTransient(bookDir_);
  releaseContent();
  error_ = Error::Cancelled;
  phase_ = Phase::Cancelled;
  if (kind_ == Kind::Download) logDownloadMetrics("cancelled");
  logMemory("job cancelled");
  return Event::Cancelled;
}

Operation::Event Operation::fail(const Error error) {
  const Phase failedPhase = phase_;
  bookSession_.reset();
  abortBrowseCache();
  error_ = error;
  if (indexFile_.isOpen()) indexFile_.close();
  if (kind_ == Kind::Download && !bookDir_.empty()) {
    removeIfExists(WeReadStore::chapterPath(bookDir_, chapterIndex_) + ".part");
    removeIfExists(WeReadStore::imageIndexPath(bookDir_, chapterIndex_) + ".part");
    cleanupTransient(bookDir_, finalPartPath_);
  } else if ((kind_ == Kind::Detail || kind_ == Kind::Sync) && !bookDir_.empty()) {
    cleanupDetailTransient(bookDir_);
  }
  releaseContent();
  phase_ = Phase::Failed;
  LOG_ERR("WR", "job failed: phase=%u error=%u", static_cast<unsigned>(failedPhase), static_cast<unsigned>(error));
  if (kind_ == Kind::Download) logDownloadMetrics("failed");
  logMemory("job failed");
  return Event::Failed;
}

Operation::Event Operation::completeJob() {
  phase_ = Phase::Complete;
  logJobComplete();
  return Event::Complete;
}

Operation::Event Operation::handleRequestError(const Error error, const Phase retryPhase) {
  if (error == Error::SessionExpired) return reauthenticate(retryPhase);
  if (error == Error::Network && !WeReadHttpClient::networkReady()) return fail(error);
  if (error == Error::Network && requestAttempt_ < kMaxRequestAttempts - 1) {
    ++requestAttempt_;
    const unsigned long delayMs = kNetworkRetryBaseMs * requestAttempt_;
    nextActionAt_ = bobo::time::millis() + delayMs;
    phase_ = retryPhase;
    LOG_INF("WR", "network retry: phase=%u retry=%u/%u delay=%u", static_cast<unsigned>(retryPhase),
            static_cast<unsigned>(requestAttempt_), static_cast<unsigned>(kMaxRequestAttempts - 1),
            static_cast<unsigned>(delayMs));
    return Event::None;
  }
  return fail(error);
}

void Operation::requestSucceeded() {
  requestAttempt_ = 0;
  nextActionAt_ = 0;
  if (kind_ != Kind::ProgressSync) {
    renewalAttempted_ = false;
    loginRecoveryAttempted_ = false;
  }
}

void Operation::guardBookSession(const char* phase) {
  if (!bookSession_.reusable()) return;
  const size_t freeHeap = bobo::sys::free_heap();
  const size_t largestBlock = bobo::sys::max_alloc_heap();
  LOG_DBG("WR", "book TLS guard: phase=%s free=%u largest=%u stack=%u", phase, static_cast<unsigned>(freeHeap),
          static_cast<unsigned>(largestBlock), static_cast<unsigned>(bobo::os::stack_low_water(nullptr)));
  if (freeHeap >= kBookSessionMinFreeHeap && largestBlock >= kBookSessionMinLargestBlock) return;
  LOG_INF("WR", "book TLS fallback: phase=%s requiredFree=%u requiredLargest=%u", phase,
          static_cast<unsigned>(kBookSessionMinFreeHeap), static_cast<unsigned>(kBookSessionMinLargestBlock));
  bookSession_.reset();
}

bool Operation::preparePaths() {
  bookDir_ = WeReadStore::bookDirectory(book_.bookId);
  outputPath_ = WeReadStore::privateBookPath(book_);
  finalPartPath_ = outputPath_ + ".part";
  tocPath_ = bookDir_ + "/toc.bin";
  nativeTextFormat_ = bobo::storage::exists((bookDir_ + "/native-txt").c_str());
  if (nativeTextFormat_) book_.bookVersion = 0;
  const std::string chaptersDir = bookDir_ + "/text";
  const std::string imagesDir = bookDir_ + "/images";
  return WeReadStore::ensureRoot() && bobo::storage::ensureDirectoryExists(bookDir_.c_str()) &&
         bobo::storage::ensureDirectoryExists(chaptersDir.c_str()) && bobo::storage::ensureDirectoryExists(imagesDir.c_str()) &&
         bobo::storage::ensureDirectoryExists("/WeRead");
}

}  // namespace WeReadClient

#endif
