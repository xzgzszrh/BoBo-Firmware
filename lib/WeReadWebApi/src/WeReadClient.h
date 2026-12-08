#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

#include "WeReadBrowse.h"
#include "WeReadHttpClient.h"
#include "WeReadProtocol.h"
#include "WeReadStore.h"

namespace WeReadClient {

struct ResponseSink;

enum class Error {
  Ok,
  Cancelled,
  Network,
  SessionExpired,
  LoginFailed,
  Protocol,
  SdCard,
  Integrity,
  Unavailable,
  Clock,
  OutOfMemory,
  WholeBookOnly,
  PaymentRequired,  // 402: the account may not read these chapters (a paid book, members only)
};

struct DownloadOptions {
  enum class ChapterScope : uint8_t {
    WholeBook,
    SelectRange,
    OnlineRead,
    StreamOnly,
  };

  WeReadStore::ImagePolicy imagePolicy = WeReadStore::ImagePolicy::Embed;
  ChapterScope chapterScope = ChapterScope::WholeBook;
};

enum class LocalOffsetBasis : uint8_t {
  None,
  VisibleText,
  RawXhtmlUtf16,
};

struct ProgressSyncInput {
  float localFraction = 0.0f;
  uint32_t localTocIndex = 0;
  uint32_t localOffset = 0;
  LocalOffsetBasis localOffsetBasis = LocalOffsetBasis::None;
};
static_assert(sizeof(ProgressSyncInput) == 16);

enum class ProgressSyncMode : uint8_t {
  Compare,
  ApplyRemote,
  UploadLocal,
};

enum class ProgressSyncOutcome : uint8_t {
  Pending,
  AlreadySynced,
  SelectionRequired,
  ApplyRemote,
  LocalUploaded,
};

struct ProgressSyncResult {
  ProgressSyncOutcome outcome = ProgressSyncOutcome::Pending;
  WeReadProtocol::RemoteProgress remote;
};

class Operation {
 public:
  ~Operation();
  enum class Kind : uint8_t { Sync, Detail, Download, ProgressSync, Browse };
  enum class ShelfCoverScope : uint8_t { None, All };
  enum class Event : uint8_t {
    None,
    QrReady,
    Authenticated,
    DetailReady,
    ChapterRangeReady,
    ChapterComplete,
    Complete,
    Cancelled,
    Failed
  };
  enum class ProgressStage : uint8_t { Chapters, Preparing, Images, Packaging };

  bool begin(Kind kind, const WeReadStore::ShelfRecord* book = nullptr, DownloadOptions options = {},
             ShelfCoverScope shelfCoverScope = ShelfCoverScope::None);
  bool beginLogin();
  bool beginStream(const char* bookId, uint32_t firstChapter, uint32_t lastChapter);
  bool beginProgressSync(const char* bookId, ProgressSyncInput input, ProgressSyncMode mode);
  bool beginBrowseCache(const WeReadStore::BookRecord& book);
  Event step(WeReadStore::WorkCallback callback = nullptr, void* callbackContext = nullptr);
  // Renew the persisted web session without opening a login UI.
  Error refreshStoredSession();
  void cancel();
  void reset();
  bool readChapter(uint32_t index, WeReadStore::TocRecord& record);
  bool setChapterRange(uint32_t first, uint32_t last);

  Error error() const { return error_; }
  uint32_t chapterCount() const { return chapterCount_; }
  ProgressStage progressStage() const { return progressStage_; }
  uint32_t progressCompleted() const { return progressCompleted_; }
  uint32_t progressTotal() const { return progressTotal_; }
  const char* progressTitle() const { return book_.title; }
  static constexpr uint8_t progressDecile(const uint32_t completed, const uint32_t total) {
    return total == 0 ? 0 : static_cast<uint8_t>((static_cast<uint64_t>(completed) * 10) / total);
  }
  const char* qrUrl() const { return url_; }
  const char* finalPath() const { return outputPath_.c_str(); }
  const ProgressSyncResult& progressSyncResult() const { return progressSyncResult_; }
  uint8_t loginAttemptCount() const { return requestAttempt_; }
  // Defined in the .cpp: millis() comes from Arduino, which this header is
  // included without on the host test builds.
  unsigned long loginElapsedMs() const;
  bool active() const;
  bool needsCoverConversionScratch() const { return coverConversionNeedsScratch(phase_, progressStage_); }

 private:
  void releaseContent();

  enum class ProgressAction : uint8_t {
    AlreadySynced,
    SelectDirection,
    ApplyRemote,
    UploadLocal,
  };

  enum class CoverCacheAction : uint8_t {
    Complete,
    ConvertSource,
    FetchSource,
  };

  enum class ShelfCoverAction : uint8_t {
    Complete,
    FetchDetail,
    FetchSource,
    ConvertSource,
  };

  enum class CoverWorkResult : uint8_t {
    Pending,
    Complete,
    Skipped,
  };

  enum class ShelfCoverPassAction : uint8_t {
    StartSources,
    StartThumbnails,
    Complete,
    Invalid,
  };

  enum class Phase : uint8_t {
    Idle,
    LoginUid,
    LoginPollWait,
    LoginPoll,
    SyncShelf,
    OrganizeShelf,
    ShelfCovers,
    Renew,
    PrepareDetail,
    FetchDetail,
    PrepareBrowseCache,
    FetchBrowse,
    FetchCover,
    ConvertCover,
    PrepareDownload,
    FetchToc,
    PrepareProgressSync,
    FetchProgress,
    DecideProgress,
    SendProgressReport,
    VerifyProgress,
    OpenToc,
    AwaitChapterRange,
    // Batch download phases (all chapter scopes).
    // FetchBatch downloads one 50-chapter archive; ExtractBatch unpacks it.
    FetchBatch,
    ExtractBatch,
    PrepareImages,
    DownloadImages,
    PackageBook,
    Complete,
    Cancelled,
    Failed,
  };

  static constexpr bool coverConversionNeedsScratch(const Phase phase, const ProgressStage stage) {
    return phase == Phase::ConvertCover || (phase == Phase::ShelfCovers && stage == ProgressStage::Packaging);
  }

  static constexpr size_t kCookieSize = 768;
  // Reader pages currently include response headers larger than 2 KB.
  static constexpr size_t kIoBufferSize = 4096;
  static constexpr size_t kUrlSize = 512;
  static constexpr uint8_t kMaxRequestAttempts = 3;
  static constexpr uint8_t kMaxImageRedirects = 5;
  static constexpr size_t kMaxApiHeaders = 12;
  static constexpr Event detailCompletionEvent(const bool coverPending) {
    return coverPending ? Event::DetailReady : Event::Complete;
  }
  static constexpr CoverCacheAction coverCacheAction(const bool hasCurrentBmp, const bool hasSource,
                                                     const bool hasUrl) {
    if (hasCurrentBmp && hasSource) return CoverCacheAction::Complete;
    if (hasSource) return CoverCacheAction::ConvertSource;
    return hasUrl ? CoverCacheAction::FetchSource : CoverCacheAction::Complete;
  }
  static constexpr ShelfCoverAction shelfCoverAction(const bool hasDetail, const bool hasCurrentBmp,
                                                     const bool hasSource, const bool hasUrl) {
    if (!hasDetail) return ShelfCoverAction::FetchDetail;
    if (hasCurrentBmp) return ShelfCoverAction::Complete;
    if (hasSource) return ShelfCoverAction::ConvertSource;
    return hasUrl ? ShelfCoverAction::FetchSource : ShelfCoverAction::Complete;
  }
  static constexpr ShelfCoverPassAction shelfCoverPassAction(const ProgressStage stage) {
    switch (stage) {
      case ProgressStage::Preparing:
        return ShelfCoverPassAction::StartSources;
      case ProgressStage::Images:
        return ShelfCoverPassAction::StartThumbnails;
      case ProgressStage::Packaging:
        return ShelfCoverPassAction::Complete;
      case ProgressStage::Chapters:
        return ShelfCoverPassAction::Invalid;
    }
    return ShelfCoverPassAction::Invalid;
  }
  static constexpr uint32_t remainingShelfCoverItems(const uint32_t cursor, const uint32_t total) {
    return cursor < total ? total - cursor : 0;
  }
  static constexpr uint32_t shelfCoverWorkCount(const ShelfCoverScope scope, const uint32_t total) {
    if (total > WeReadStore::kLargeShelfThreshold) return 0;
    switch (scope) {
      case ShelfCoverScope::None:
        return 0;
      case ShelfCoverScope::All:
        return total;
    }
    return 0;
  }
  static constexpr Phase shelfCoverResumePhase() { return Phase::ShelfCovers; }
  static constexpr bool imageAttemptPending(const uint8_t attempts) { return attempts < 2; }
  static constexpr bool imageRedirectAllowed(const uint8_t redirects) { return redirects < kMaxImageRedirects; }
  static WeReadProtocol::ImageType selectCoverUrl(const char* detailUrl, const char* shelfUrl, char* output,
                                                  const size_t outputSize) {
    if (!output || outputSize == 0) return WeReadProtocol::ImageType::None;
    output[0] = '\0';
    WeReadProtocol::ImageType type = WeReadProtocol::normalizeCoverImageUrl(detailUrl, output, outputSize);
    if (type != WeReadProtocol::ImageType::None) return type;
    output[0] = '\0';
    type = WeReadProtocol::normalizeCoverImageUrl(shelfUrl, output, outputSize);
    if (type != WeReadProtocol::ImageType::None) return type;
    output[0] = '\0';
    return type;
  }
  static constexpr bool validChapterRange(const uint32_t first, const uint32_t last, const uint32_t count) {
    return count > 0 && first <= last && last < count;
  }
  static constexpr uint32_t chapterRangeCount(const uint32_t first, const uint32_t last, const uint32_t count) {
    return validChapterRange(first, last, count) ? last - first + 1 : 0;
  }
  static constexpr bool wholeChapterRange(const uint32_t first, const uint32_t last, const uint32_t count) {
    return validChapterRange(first, last, count) && first == 0 && last == count - 1;
  }
  static constexpr ProgressAction progressAction(const ProgressSyncMode mode, const bool samePosition) {
    if (samePosition) return ProgressAction::AlreadySynced;
    switch (mode) {
      case ProgressSyncMode::Compare:
        return ProgressAction::SelectDirection;
      case ProgressSyncMode::ApplyRemote:
        return ProgressAction::ApplyRemote;
      case ProgressSyncMode::UploadLocal:
        return ProgressAction::UploadLocal;
    }
    return ProgressAction::SelectDirection;
  }

  bool failBegin(Error error);
  void enterOrLogin(Phase first);
  void startLogin(Phase resume);
  void requestAuthentication(Phase resume);
  Event reauthenticate(Phase resume);
  void abortBrowseCache();
  Event fail(Error error);
  Event completeJob();
  // Re-authenticates on SessionExpired, retries network errors with backoff,
  // and fails the job otherwise.
  Event handleRequestError(Error error, Phase retryPhase);
  void requestSucceeded();
  bool prepareApiHeaders(WeReadHttpClient::Header (&headers)[kMaxApiHeaders], size_t& headerCount, const char* accept,
                         bool jsonBody);
  Error apiRequest(const char* method, const char* path, const uint8_t* body, size_t bodySize, ResponseSink& sink,
                   WeReadHttpClient::Session* reusableSession = nullptr);
  void guardBookSession(const char* phase);
  bool preparePaths();
  Error fetchLoginUid();
  Error pollLogin();
  Error renewSession();
  Error syncShelfOnce();
  Error organizeShelfOnce();
  Event stepShelfCovers();
  bool loadShelfCoverBook(ShelfCoverAction& action);
  void beginShelfCoverPass(ProgressStage stage);
  void advanceShelfCoverItem();
  void skipRemainingShelfCoverItems();
  void logShelfCoverPass(const char* stage) const;
  Error fetchDetailOnce();
  Error fetchCoverSource(CoverWorkResult& result);
  Error convertCoverSource(bool& converted);
  Error fetchTocOnce();
  Error fetchProgressOnce();
  Error sendProgressOnce();
  float normalizedRemoteProgress() const;
  bool sameRemotePosition() const;
  void persistInitialProgress();
  Error decideProgress();
  void startDownloadMetrics();
  void logDownloadMetrics(const char* result) const;
  Event cancelNow();
  Error prepareImageWork(WeReadStore::WorkCallback callback, void* callbackContext);
  Event downloadNextImage();
  Error requestImage(WeReadStore::ImageRecord& image, WeReadStore::ImageWorkState& state, uint8_t& attempts,
                     uint8_t& redirects, bool trackProgress, WeReadProtocol::ImageType* detectedType = nullptr);
  void beginBatchDownload();
  // Fetches one 50-chapter archive from /book/chapterdownload and writes it to
  // <bookDir>/batch_NNNN.zip. Captures the `encryptkey` response header into batchEncryptKey_.
  Error fetchBatchOnce();
  // Decrypts batchEncryptKey_ with the session vid, then calls
  // WeReadArchive::Extractor::extract() to unpack the batch archive into chapter files.
  Event extractBatchOnce();
  Event advanceBatch(uint32_t chapters);
  Event finishImagePhase();

  Phase phase_ = Phase::Idle;
  Phase resumePhase_ = Phase::Idle;
  Kind kind_ = Kind::Sync;
  ShelfCoverScope shelfCoverScope_ = ShelfCoverScope::None;
  Error error_ = Error::Ok;
  ProgressStage progressStage_ = ProgressStage::Chapters;
  DownloadOptions options_;
  ProgressSyncInput progressSyncInput_;
  ProgressSyncMode progressSyncMode_ = ProgressSyncMode::Compare;
  ProgressSyncResult progressSyncResult_;
  WeReadStore::Session session_;
  WeReadStore::BookRecord book_;
  std::unique_ptr<char[]> shelfCoverUrl_;
  WeReadStore::TocRecord chapter_;
  WeReadHttpClient::Session bookSession_;
  bobo::storage::File indexFile_;
  uint32_t chapterCount_ = 0;
  uint32_t firstChapterIndex_ = 0;
  uint32_t lastChapterIndex_ = 0;
  uint32_t chapterIndex_ = 0;
  uint32_t progressCompleted_ = 0;
  uint32_t progressTotal_ = 0;
  uint32_t progressChapterOffset_ = 0;
  uint32_t workCount_ = 0;
  uint32_t workCursor_ = 0;
  uint32_t workCompleted_ = 0;
  uint32_t workCached_ = 0;
  uint32_t workSkipped_ = 0;
  uint32_t imageRedirects_ = 0;
  uint32_t imageFilesCreated_ = 0;
  uint64_t imageBytes_ = 0;
  uint8_t requestAttempt_ = 0;
  uint8_t progressVerifyAttempts_ = 0;
  uint8_t versionRecoveryAttempts_ = 0;
  bool nativeTextFormat_ = false, batchRetryReady_ = false;
  bool batchCached_ = false;
  uint8_t coverAttempts_ = 0;
  uint8_t coverRedirects_ = 0;
  WeReadStore::ImageWorkState coverState_ = WeReadStore::ImageWorkState::Pending;
  bool cancelRequested_ = false;
  bool renewalAttempted_ = false;
  bool loginRecoveryAttempted_ = false;
  bool loginConfirmed_ = false;
  unsigned long loginStartedAt_ = 0;
  unsigned long nextActionAt_ = 0;
  unsigned long workStartedAt_ = 0;
  // Pipeline starts after chapter selection/TOC loading, excluding initial login and TOC requests.
  unsigned long downloadStartedAt_ = 0;
  int responseStatus_ = 0;
  char previousVid_[64] = {};
  char loginUid_[128] = {};
  float initialProgressFraction_ = 0.0f;
  bool initialProgressValid_ = false;
  WeReadBrowse::CacheManifest browseManifest_;
  bool browseCacheActive_ = false;
  char imageHost_[128] = {};
  WeReadProtocol::ImageType coverType_ = WeReadProtocol::ImageType::None;
  char cookie_[kCookieSize] = {};
  char url_[kUrlSize] = {};
  uint8_t ioBuffer_[kIoBufferSize] = {};
  std::string bookDir_;
  std::string tocPath_;
  std::string outputPath_;
  std::string finalPartPath_;
  // Batch download state.
  // batchIndex_ counts 50-chapter batches; reset by OpenToc / setChapterRange.
  // batchEncryptKey_ holds the raw base64 `encryptkey` response header; 64
  // bytes is sufficient for AES-128 base64 plus null terminator.
  uint32_t batchIndex_ = 0;
  char batchEncryptKey_[64] = {};
};
static_assert(sizeof(Operation) <= 8 * 1024, "WeRead operation exceeds its fixed heap budget");

}  // namespace WeReadClient
