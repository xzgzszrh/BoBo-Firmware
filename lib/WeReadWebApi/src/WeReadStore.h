#pragma once

#include <bobo/storage.h>
#include <SdPaths.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace WeReadStore {

using WorkCallback = void (*)(void*);

constexpr const char* kRoot = sdpaths::kWeReadDir;
constexpr const char* kDisclaimerAcceptancePath = BOBO_SD_WEREAD_DIR "/disclaimer.accepted";
constexpr const char* kSessionPath = BOBO_SD_WEREAD_DIR "/session.bin";
constexpr const char* kShelfPath = BOBO_SD_WEREAD_DIR "/shelf.bin";
constexpr const char* kSyncStatePath = BOBO_SD_WEREAD_DIR "/sync.bin";
constexpr uint32_t kShelfMagic = 0x37535257;            // WRS7
constexpr uint32_t kTocMagic = 0x32545257;              // WRT2
constexpr uint32_t kImageMagic = 0x32495257;            // WRI2
constexpr uint32_t kImageWorkMagic = 0x31504957;        // WIP1
constexpr uint32_t kBookOptionsMagic = 0x314F5257;      // WRO1
constexpr uint32_t kBookDetailMagic = 0x31444257;       // WBD1
constexpr uint32_t kInitialProgressMagic = 0x31505257;  // WRP1
constexpr uint32_t kSyncStateMagic = 0x31535357;        // WSS1
constexpr uint16_t kIndexVersion = 1;
constexpr uint16_t kBookOptionsVersion = 1;
constexpr uint16_t kBookDetailVersion = 1;
constexpr uint16_t kBookDetailHeaderSize = 1024;
constexpr uint32_t kMaxBookIntroBytes = 64 * 1024;
constexpr uint16_t kBookDetailIntroTruncated = 1U << 0;
constexpr uint32_t kLargeShelfThreshold = 500;
constexpr uint32_t kRecentShelfWindow = 20;
// Shelf cover thumbnails match the shelf's drawn cover slot (3 x 3 portrait
// grid), so they blit 1:1 instead of rescaling a dithered image. This library
// cannot see components/UiDensity.h, so the board check is spelled out here.
#if defined(FREEINK_DEVICE_METALIO_EINK4PLUS) && FREEINK_DEVICE_METALIO_EINK4PLUS
constexpr int kCoverThumbWidth = 132;
constexpr int kCoverThumbHeight = 190;
#else
constexpr int kCoverThumbWidth = 112;
constexpr int kCoverThumbHeight = 164;
#endif

enum class ImagePolicy : uint8_t {
  Embed,
  Exclude,
};

struct BookOptions {
  uint32_t magic = kBookOptionsMagic;
  uint16_t version = kBookOptionsVersion;
  ImagePolicy imagePolicy = ImagePolicy::Embed;
  uint8_t reserved = 0;
};
static_assert(sizeof(BookOptions) == 8);

// initial-progress.bin holds the cloud's book fraction (shelf, skill or a
// download's prefetch); local-progress.bin the fraction this device last
// showed. Same layout, different magic.
struct InitialProgress {
  uint32_t magic = kInitialProgressMagic;
  uint32_t millionths = 0;
};
static_assert(sizeof(InitialProgress) == 8);
constexpr uint32_t kLocalProgressMagic = 0x314C5257;  // WRL1

// A book's reading position in the cloud as last read by the shelf sync or a
// progress fetch. Times are server-clock epoch seconds.
constexpr const char* kCloudPositionsPath = BOBO_SD_WEREAD_DIR "/cloud-progress.bin";
constexpr uint32_t kCloudPositionMagic = 0x31504357;  // WCP1
struct CloudPosition {
  char bookId[64] = {};
  uint32_t chapterUid = 0;
  uint32_t chapterIndex = 0;
  uint32_t chapterOffset = 0;
  uint32_t percent = 0;    // whole percent
  uint32_t updatedAt = 0;  // the cloud's updateTime for this position
  uint32_t fetchedAt = 0;  // serverNow() when it was read; 0 when unknown
};
static_assert(sizeof(CloudPosition) == 88);

// What the background sync service remembers across reboots. Kept apart from
// the session so signing out does not lose the shelf cursor, and apart from
// shelf.bin so a shelf rewrite does not lose the sync clock.
struct SyncState {
  uint32_t magic = kSyncStateMagic;
  // Epoch seconds of the last successful shelf sync; 0 when never synced. The
  // Me tab renders "synced N minutes ago" from this, and the scheduler uses it
  // to decide whether a silent sync is due.
  uint32_t lastShelfSyncAt = 0;
  // Epoch seconds of the last reading-progress upload that the server
  // acknowledged. Drives the offline backlog: anything newer than this that is
  // queued locally still needs to go up.
  uint32_t lastProgressUploadAt = 0;
  // Server-side shelf cursor, so a later switch to incremental /shelf/sync
  // does not need another on-disk format change.
  uint32_t shelfSyncKey = 0;
  uint8_t reserved[16] = {};
};
static_assert(sizeof(SyncState) == 32);

struct Session {
  char vid[64] = {};
  char skey[384] = {};
  char rt[384] = {};

  bool valid() const { return vid[0] != '\0' && skey[0] != '\0'; }
  void clear();
  bool setCookie(const char* name, const char* value, size_t valueLen);
  bool cookieHeader(char* out, size_t outSize) const;
};

// How a shelf entry must be read. WeRead mixes several product lines into one
// shelf and each needs a different reader: an ebook streams XHTML chapters, an
// official-account entry is a feed of short articles with its own chapter
// semantics, comics are image-only, and audio books have no text at all. The
// Linux client sidesteps the problem by filtering every non-ebook category out
// of its shelf query; we keep them visible but segregated so the shelf tab can
// route each kind to the reader that understands it.
enum class BookKind : uint8_t {
  Ebook,
  OfficialAccount,
  Comic,
  Audio,
  Unknown,
};

// Classifies a shelf entry from the signals /web/shelf/sync actually carries,
// confirmed against a live account:
//   - `type`: 0 for a normal book, 3 for an official account. This is the
//     authoritative flag; official-account entries also use an "MP_WXS_"
//     bookId prefix and carry no `category` at all, so matching on category
//     text (as the Linux client's SQL does) would never fire here.
//   - `isEPUBComics`: 1 for a comic, whose chapters are images rather than
//     text.
// Audio books never appear in `books`; the response puts them in a separate
// `lectureBooks` array, which this firmware does not read.
BookKind classifyBook(const char* bookId, uint32_t type, bool epubComics);

struct ShelfRecord {
  char bookId[64] = {};
  char title[192] = {};
  char author[96] = {};
  char coverUrl[512] = {};
  // Hyphenated taxonomy such as "医学健康-医学". Absent for official accounts.
  char category[64] = {};
  uint32_t readUpdateTime = 0;
  // Book content version, needed to address chapter downloads for this exact
  // revision of the book.
  uint32_t bookVersion = 0;
  // Server-side reading progress in per-mille (0..1000) and the account's
  // cumulative seconds in this book. Both arrive in the response's separate
  // `bookProgress` array rather than on the book object, so they are filled in
  // by a second pass once the whole response has been parsed.
  uint32_t progressPerMille = 0;
  uint32_t readingTimeSec = 0;
  uint32_t lastChapterIdx = 0;
  BookKind kind = BookKind::Unknown;
  // The account marked this book as finished reading (`finishReading`), which
  // is not the same as the book being completely published (`finished`).
  uint8_t finished = 0;
  uint8_t reserved[2] = {};
};
static_assert(sizeof(ShelfRecord) == 952);

struct BookRecord {
  char bookId[64] = {};
  char title[192] = {};
  char author[96] = {};
  uint32_t readUpdateTime = 0;
  uint32_t bookVersion = 0;
};
static_assert(sizeof(BookRecord) == 360);

BookRecord bookRecord(const ShelfRecord& shelf);

enum class ShelfSortResult : uint8_t {
  Ok,
  Degraded,
  StorageError,
};

struct BookDetailHeader {
  uint32_t magic = kBookDetailMagic;
  uint16_t version = kBookDetailVersion;
  uint16_t headerSize = kBookDetailHeaderSize;
  uint32_t introLength = 0;
  uint16_t newRating = 0;
  uint16_t flags = 0;
  uint32_t newRatingCount = 0;
  uint32_t totalWords = 0;
  char title[192] = {};
  char author[96] = {};
  char publisher[96] = {};
  char category[96] = {};
  char coverUrl[512] = {};
  uint8_t reserved[8] = {};
};
static_assert(sizeof(BookDetailHeader) == kBookDetailHeaderSize);

struct TocRecord {
  char chapterUid[64] = {};
  char title[192] = {};
  uint32_t wordCount = 0;
  uint32_t chapterIdx = 0;
  uint8_t paid = 0;
  uint8_t reserved[3] = {};
};
static_assert(sizeof(TocRecord) == 268);

struct ImageRecord {
  char href[64] = {};
  char url[512] = {};
};
static_assert(sizeof(ImageRecord) == 576);

enum class ImageWorkState : uint8_t {
  Pending,
  Complete,
  Skipped,
};

struct ImageWorkRecord {
  ImageRecord image;
  ImageWorkState state = ImageWorkState::Pending;
  uint8_t attempts = 0;
  uint8_t redirects = 0;
  uint8_t reserved = 0;
};
static_assert(sizeof(ImageWorkRecord) == 580);

class IndexWriter {
 public:
  bool begin(const std::string& finalPath, uint32_t magic, uint16_t recordSize);
  bool append(const void* record);
  bool finish();
  void abort();
  uint32_t count() const { return count_; }

 private:
  bobo::storage::File file_;
  std::string finalPath_;
  std::string tempPath_;
  uint32_t magic_ = 0;
  uint32_t count_ = 0;
  uint16_t recordSize_ = 0;
  bool active_ = false;
};

class BookDetailWriter {
 public:
  bool begin(const std::string& bookDir);
  bool appendIntro(const uint8_t* data, size_t len);
  bool finish(BookDetailHeader header);
  void abort();

 private:
  bobo::storage::File file_;
  std::string finalPath_;
  std::string partPath_;
  uint32_t introLength_ = 0;
  bool truncated_ = false;
  bool active_ = false;
};

bool ensureRoot();
// One-time removal of obsolete development content; account/progress data is preserved.
bool removeObsoleteContent();
bool hasAcceptedDisclaimer();
bool acceptDisclaimer();
// In-memory web-session view; never opens SD or refreshes authentication.
// Unknown until a normal load/login has run. Cookie getter is for explicitly
// consented support uploads only; never call from USB or snapshot collection.
bool cachedSessionKnown();
bool hasCachedSession();
bool copyCachedSessionCookie(char* out, size_t capacity);
bool loadSession(Session& session, bool native = false);
bool saveSession(const Session& session, bool native = false);
bool clearSession();
bool clearShelf();
bool clearSyncState();
bool clearCache();

bool openShelf(bobo::storage::File& file, uint32_t& count);
bool isBookOnShelf(const char* bookId);
bool addBookToShelf(const ShelfRecord& record);
// Read-write handle over shelf.bin, for the pass that folds the response's
// separate bookProgress array back into the records it belongs to.
bool openShelfForUpdate(bobo::storage::File& file, uint32_t& count);
bool updateShelfRecord(bobo::storage::File& file, uint32_t count, uint32_t index, const ShelfRecord& record);
ShelfSortResult sortShelfByRecent();
bool openToc(const std::string& path, bobo::storage::File& file, uint32_t& count);
bool openImageIndex(const std::string& path, bobo::storage::File& file, uint32_t& count);
bool openImageWorkIndexForUpdate(const std::string& path, bobo::storage::File& file, uint32_t& count);
bool readShelfRecord(bobo::storage::File& file, uint32_t index, ShelfRecord& record);
bool readTocRecord(bobo::storage::File& file, uint32_t index, TocRecord& record);
bool readImageRecord(bobo::storage::File& file, uint32_t index, ImageRecord& record);
bool readImageWorkRecord(bobo::storage::File& file, uint32_t index, ImageWorkRecord& record);
bool updateImageWorkRecord(bobo::storage::File& file, uint32_t count, uint32_t index, const ImageWorkRecord& record);

std::string bookDirectory(const char* bookId);
std::string tocPath(const char* bookId);
bool findTocIndex(const std::string& tocPath, const char* chapterUid, uint32_t& index);
std::string chapterPath(const std::string& bookDir, uint32_t chapterIndex);
std::string privateChapterPath(const std::string& bookDir, uint32_t chapterIndex);
std::string nativeSourceChapterPath(const std::string& bookDir, uint32_t chapterIndex);
std::string readableChapterPath(const std::string& bookDir, uint32_t chapterIndex);
bool isPrivateChapterDownloaded(const char* bookId, uint32_t chapterIndex);
std::string privateBookPath(const BookRecord& book);
std::string legacyBookPath(const BookRecord& book);
bool isBookComplete(const char* bookId);
bool preparePrivateReaderCache(const char* bookId, const std::string& cachePath, bool restoreLegacy = false);
bool markBookComplete(const char* bookId, uint32_t count, bool chaptersVerified = false);
bool legacyBatchChapter(const std::string& bookDir, uint32_t fileIndex);
bool legacyPackagedBook(const std::string& bookDir);
uint32_t sourceChapterIndex(const std::string& bookDir, uint32_t tocIndex, const TocRecord& record);
std::string imageIndexPath(const std::string& bookDir, uint32_t chapterIndex);
std::string imageWorkPath(const std::string& bookDir);
std::string optionsPath(const std::string& bookDir);
std::string initialProgressPath(const char* bookId);
std::string detailPath(const std::string& bookDir);
// Shelf thumbnail. The name carries kCoverThumbWidth x kCoverThumbHeight, so a
// size change makes every cover regenerate from its source image.
std::string coverPath(const std::string& bookDir);
// Thumbnail written before the size-tagged name; display fallback only, until
// the current-size thumbnail exists.
std::string legacyCoverPath(const std::string& bookDir);
std::string finalBookPath(const ShelfRecord& book);
std::string finalBookPath(const BookRecord& book);
bool saveBookPathMapping(const char* bookId, const std::string& path);
bool findBookIdForPath(const std::string& path, char* bookId, size_t bookIdSize);
bool parseGeneratedChapterHref(const std::string& href, uint32_t& tocIndex);
bool isChapterDownloaded(const char* bookId, uint32_t chapterIndex);
bool mapFractionToChapter(const std::string& path, float fraction, TocRecord& chapter, uint32_t& chapterOffset);
bool mapVisibleOffsetToChapter(const std::string& path, uint32_t tocIndex, uint32_t visibleTextOffset,
                               TocRecord& chapter, uint32_t& chapterOffset, float& fraction);
bool mapNativeOffsetToChapter(const std::string& path, uint32_t tocIndex, uint32_t nativeOffset, TocRecord& chapter,
                              uint32_t& chapterOffset);
bool mapChapterToFraction(const std::string& path, const char* chapterUid, uint32_t chapterOffset, float& fraction);
bool mapChapterToPosition(const std::string& path, const char* chapterUid, uint32_t chapterOffset, uint32_t& tocIndex,
                          float& chapterFraction, float& bookFraction);

bool loadBookOptions(const std::string& bookDir, BookOptions& options);
bool saveBookOptions(const std::string& bookDir, const BookOptions& options);
bool loadInitialProgress(const char* bookId, float& fraction);
bool saveInitialProgress(const char* bookId, float fraction);
bool clearInitialProgress(const char* bookId);
bool loadLocalProgress(const char* bookId, float& fraction);
// Written as the reader turns pages: a plain overwrite, no part file.
bool saveLocalProgress(const char* bookId, float fraction);

// Server clock, calibrated from the Date header of a WeRead response this
// boot (millis-based, so a system clock step does not move it). 0 until then.
void noteServerDate(const char* httpDate);
uint32_t serverNow();

// cloud-progress.bin: one record per book, rewritten whole by the shelf sync
// and updated in place by a single-book progress fetch.
class CloudPositionWriter {
 public:
  bool begin();
  bool append(const CloudPosition& position);
  bool finish();
  void abort();

 private:
  IndexWriter writer_;
};
bool findCloudPosition(const char* bookId, CloudPosition& out);
bool storeCloudPosition(const CloudPosition& position);
// Read recently enough to act on without asking the cloud again.
bool cloudPositionFresh(const CloudPosition& position);
bool openBookDetail(const std::string& bookDir, BookDetailHeader& header, bobo::storage::File& file);
bool atomicReplace(const std::string& partPath, const std::string& finalPath);
bool looksLikeZip(const std::string& path);

class StoreOnlyZipWriter {
 public:
  bool begin(const std::string& outputPath, const std::string& centralPath, uint8_t* buffer, size_t bufferSize);
  bool addBuffer(const char* name, const uint8_t* data, size_t len);
  bool addFile(const char* name, const std::string& sourcePath, WorkCallback callback = nullptr,
               void* callbackContext = nullptr);
  bool finish(WorkCallback callback = nullptr, void* callbackContext = nullptr);
  void abort();

 private:
  struct CentralRecord {
    char name[96] = {};
    uint32_t crc = 0;
    uint32_t size = 0;
    uint32_t localOffset = 0;
    uint16_t flags = 0;
  };

  bool writeLocalHeader(const char* name, uint16_t flags, uint32_t crc, uint32_t size);
  bool appendCentral(const CentralRecord& record);
  bool writeCentralHeader(const CentralRecord& record);
  bool writeU16(bobo::storage::File& file, uint16_t value);
  bool writeU32(bobo::storage::File& file, uint32_t value);
  bool writeBytes(bobo::storage::File& file, const void* data, size_t len);

  bobo::storage::File output_;
  bobo::storage::File central_;
  uint8_t* buffer_ = nullptr;
  size_t bufferSize_ = 0;
  std::string outputPath_;
  std::string centralPath_;
  uint16_t entryCount_ = 0;
  bool active_ = false;
};

}  // namespace WeReadStore
