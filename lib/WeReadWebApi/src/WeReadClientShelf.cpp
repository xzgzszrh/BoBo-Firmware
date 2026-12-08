#include "WeReadClient.h"
#include <bobo/time.h>
#ifdef ENABLE_CHINESE_VERSION

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <StreamingJsonParser.h>
#include <strings.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "WeReadClientInternal.h"

namespace WeReadClient {
namespace {

// Stores a cover URL in its canonical https form. A URL the normalizer cannot
// rewrite is kept verbatim when it still names an http(s) resource: the
// on-demand cover fetcher retries those, and a blank field would hide the
// cover for good.
template <size_t N>
void normalizeCoverField(char (&url)[N]) {
  char normalized[N] = {};
  if (WeReadProtocol::normalizeCoverImageUrl(url, normalized, sizeof(normalized)) !=
      WeReadProtocol::ImageType::None) {
    memcpy(url, normalized, sizeof(normalized));
    return;
  }
  if (strncasecmp(url, "https://", 8) != 0 && strncasecmp(url, "http://", 7) != 0) url[0] = '\0';
}

enum class ShelfField : uint8_t {
  None,
  Books,
  BookProgress,
  BookId,
  Title,
  Author,
  Cover,
  Category,
  Type,
  EpubComics,
  Version,
  LastChapterIdx,
  ReadUpdateTime,
  Finished,
  Progress,
  ReadingTime,
  ChapterUid,
  ChapterIdx,
  ChapterOffset,
  UpdateTime,
  ErrorCode
};

// The shelf response reports per-book reading progress in a `bookProgress`
// array that sits beside `books` rather than inside it, and the two are not
// guaranteed to arrive in a useful order. Buffering the progress entries while
// streaming and folding them in afterwards avoids holding whole book records
// in RAM just to wait for their progress.
//
// Entries are keyed by a 32-bit hash of the bookId instead of the 64-byte id
// itself: 1000 books cost 12 KB this way rather than 76 KB. A hash collision
// would attribute one book's reading time to another -- cosmetic, and far
// cheaper than the memory the exact key would cost.
struct ShelfProgressEntry {
  uint32_t bookIdHash = 0;
  uint32_t progressPerMille = 0;
  uint32_t readingTimeSec = 0;
};

// Enough for a very large shelf; past this the remaining entries are dropped
// and those books simply show no progress.
constexpr size_t kMaxShelfProgressEntries = 2048;

struct ShelfJsonContext {
  StreamingJsonParser* parser = nullptr;
  WeReadStore::IndexWriter writer;
  WeReadStore::ShelfRecord current;
  std::vector<ShelfProgressEntry> progress;
  ShelfProgressEntry currentProgress;
  char currentProgressBookId[64] = {};
  // Each bookProgress entry's exact position goes straight to
  // cloud-progress.bin as it closes; nothing of it stays in RAM.
  WeReadStore::CloudPositionWriter cloud;
  WeReadStore::CloudPosition currentCloud;
  bool cloudActive = false;
  ShelfField field = ShelfField::None;
  uint32_t currentType = 0;
  bool currentEpubComics = false;
  int depth = 0;
  int booksDepth = -1;
  int bookDepth = -1;
  int progressDepth = -1;
  int progressEntryDepth = -1;
  int errorCode = 0;
  bool inBooks = false;
  bool inBook = false;
  bool inProgress = false;
  bool inProgressEntry = false;
  bool rootClosed = false;
  bool writeFailed = false;
};

void shelfKey(void* raw, const char* key, size_t) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  if (strcmp(key, "books") == 0) {
    ctx.field = ShelfField::Books;
  } else if (strcmp(key, "bookProgress") == 0) {
    ctx.field = ShelfField::BookProgress;
  } else if (strcmp(key, "bookId") == 0) {
    ctx.field = ShelfField::BookId;
  } else if (strcmp(key, "title") == 0) {
    ctx.field = ShelfField::Title;
  } else if (strcmp(key, "author") == 0) {
    ctx.field = ShelfField::Author;
  } else if (strcmp(key, "cover") == 0) {
    ctx.field = ShelfField::Cover;
  } else if (strcmp(key, "category") == 0) {
    ctx.field = ShelfField::Category;
  } else if (strcmp(key, "type") == 0) {
    ctx.field = ShelfField::Type;
  } else if (strcmp(key, "isEPUBComics") == 0) {
    ctx.field = ShelfField::EpubComics;
  } else if (strcmp(key, "version") == 0) {
    ctx.field = ShelfField::Version;
  } else if (strcmp(key, "lastChapterIdx") == 0) {
    ctx.field = ShelfField::LastChapterIdx;
  } else if (strcmp(key, "readUpdateTime") == 0) {
    ctx.field = ShelfField::ReadUpdateTime;
  } else if (strcmp(key, "finishReading") == 0) {
    ctx.field = ShelfField::Finished;
  } else if (strcmp(key, "progress") == 0) {
    ctx.field = ShelfField::Progress;
  } else if (strcmp(key, "readingTime") == 0) {
    ctx.field = ShelfField::ReadingTime;
  } else if (strcmp(key, "chapterUid") == 0) {
    ctx.field = ShelfField::ChapterUid;
  } else if (strcmp(key, "chapterIdx") == 0) {
    ctx.field = ShelfField::ChapterIdx;
  } else if (strcmp(key, "chapterOffset") == 0) {
    ctx.field = ShelfField::ChapterOffset;
  } else if (strcmp(key, "updateTime") == 0) {
    ctx.field = ShelfField::UpdateTime;
  } else if (strcmp(key, "errcode") == 0 || strcmp(key, "errCode") == 0) {
    ctx.field = ShelfField::ErrorCode;
  } else {
    ctx.field = ShelfField::None;
  }
}

void shelfValue(void* raw, const char* value, const size_t len) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  if (ctx.inBook && ctx.depth == ctx.bookDepth) {
    switch (ctx.field) {
      case ShelfField::BookId:
        copyDecoded(value, len, ctx.current.bookId, sizeof(ctx.current.bookId));
        break;
      case ShelfField::Title:
        copyDecoded(value, len, ctx.current.title, sizeof(ctx.current.title));
        break;
      case ShelfField::Author:
        copyDecoded(value, len, ctx.current.author, sizeof(ctx.current.author));
        break;
      case ShelfField::Cover:
        copyDecoded(value, len, ctx.current.coverUrl, sizeof(ctx.current.coverUrl));
        normalizeCoverField(ctx.current.coverUrl);
        break;
      case ShelfField::Category:
        copyDecoded(value, len, ctx.current.category, sizeof(ctx.current.category));
        break;
      case ShelfField::Type:
        ctx.currentType = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::EpubComics:
        ctx.currentEpubComics = WeReadProtocol::parseUint32OrZero(value, len) != 0;
        break;
      case ShelfField::Version:
        ctx.current.bookVersion = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::LastChapterIdx:
        ctx.current.lastChapterIdx = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::ReadUpdateTime:
        ctx.current.readUpdateTime = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::Finished:
        ctx.current.finished = WeReadProtocol::parseUint32OrZero(value, len) != 0 ? 1 : 0;
        break;
      default:
        break;
    }
  } else if (ctx.inProgressEntry && ctx.depth == ctx.progressEntryDepth) {
    switch (ctx.field) {
      case ShelfField::BookId:
        copyDecoded(value, len, ctx.currentProgressBookId, sizeof(ctx.currentProgressBookId));
        break;
      case ShelfField::Progress:
        // The shelf reports whole percent; records keep per-mille so a later
        // switch to the finer-grained /web/book/getProgress value needs no
        // on-disk format change.
        ctx.currentProgress.progressPerMille =
            std::min<uint32_t>(1000U, WeReadProtocol::parseUint32OrZero(value, len) * 10U);
        ctx.currentCloud.percent = ctx.currentProgress.progressPerMille / 10U;
        break;
      case ShelfField::ReadingTime:
        ctx.currentProgress.readingTimeSec = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::ChapterUid:
        ctx.currentCloud.chapterUid = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::ChapterIdx:
        ctx.currentCloud.chapterIndex = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::ChapterOffset:
        ctx.currentCloud.chapterOffset = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case ShelfField::UpdateTime:
        ctx.currentCloud.updatedAt = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      default:
        break;
    }
  }

  if (ctx.field == ShelfField::ErrorCode) ctx.errorCode = atoi(value);
  ctx.field = ShelfField::None;
}

void shelfObjectStart(void* raw) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  ++ctx.depth;
  if (ctx.inBooks && ctx.depth == ctx.booksDepth + 1) {
    memset(&ctx.current, 0, sizeof(ctx.current));
    ctx.currentType = 0;
    ctx.currentEpubComics = false;
    ctx.bookDepth = ctx.depth;
    ctx.inBook = true;
  } else if (ctx.inProgress && ctx.depth == ctx.progressDepth + 1) {
    ctx.currentProgress = ShelfProgressEntry{};
    ctx.currentProgressBookId[0] = '\0';
    ctx.currentCloud = WeReadStore::CloudPosition{};
    ctx.progressEntryDepth = ctx.depth;
    ctx.inProgressEntry = true;
  }
  ctx.field = ShelfField::None;
}

void shelfObjectEnd(void* raw) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  if (ctx.inBook && ctx.depth == ctx.bookDepth) {
    if (ctx.current.bookId[0]) {
      ctx.current.kind = WeReadStore::classifyBook(ctx.current.bookId, ctx.currentType, ctx.currentEpubComics);
      if (!ctx.writer.append(&ctx.current)) ctx.writeFailed = true;
    }
    ctx.inBook = false;
    ctx.bookDepth = -1;
  }
  if (ctx.inProgressEntry && ctx.depth == ctx.progressEntryDepth) {
    if (ctx.currentProgressBookId[0] && ctx.progress.size() < kMaxShelfProgressEntries) {
      ctx.currentProgress.bookIdHash =
          WeReadProtocol::hashAppId(ctx.currentProgressBookId, strlen(ctx.currentProgressBookId));
      ctx.progress.push_back(ctx.currentProgress);
    }
    if (ctx.cloudActive && ctx.currentProgressBookId[0] && ctx.currentCloud.chapterUid) {
      memcpy(ctx.currentCloud.bookId, ctx.currentProgressBookId, sizeof(ctx.currentCloud.bookId));
      ctx.currentCloud.fetchedAt = WeReadStore::serverNow();
      if (!ctx.cloud.append(ctx.currentCloud)) ctx.cloudActive = false;
    }
    ctx.inProgressEntry = false;
    ctx.progressEntryDepth = -1;
  }
  if (ctx.depth == 1) ctx.rootClosed = true;
  if (ctx.depth > 0) --ctx.depth;
  ctx.field = ShelfField::None;
}

void shelfArrayStart(void* raw) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  ++ctx.depth;
  if (ctx.field == ShelfField::Books) {
    ctx.inBooks = true;
    ctx.booksDepth = ctx.depth;
  } else if (ctx.field == ShelfField::BookProgress) {
    ctx.inProgress = true;
    ctx.progressDepth = ctx.depth;
  }
  ctx.field = ShelfField::None;
}

void shelfArrayEnd(void* raw) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  if (ctx.inBooks && ctx.depth == ctx.booksDepth) {
    ctx.inBooks = false;
    ctx.booksDepth = -1;
  }
  if (ctx.inProgress && ctx.depth == ctx.progressDepth) {
    ctx.inProgress = false;
    ctx.progressDepth = -1;
  }
  if (ctx.depth > 0) --ctx.depth;
  ctx.field = ShelfField::None;
}

JsonCallbacks shelfCallbacks(ShelfJsonContext* ctx) {
  return {ctx,     shelfKey,         shelfValue,     shelfValue,      nullptr,
          nullptr, shelfObjectStart, shelfObjectEnd, shelfArrayStart, shelfArrayEnd,
          nullptr};
}

bool resetShelf(void* raw) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  ctx.writer.abort();
  if (!ctx.writer.begin(WeReadStore::kShelfPath, WeReadStore::kShelfMagic, sizeof(WeReadStore::ShelfRecord))) {
    return false;
  }
  memset(&ctx.current, 0, sizeof(ctx.current));
  ctx.field = ShelfField::None;
  ctx.depth = 0;
  ctx.booksDepth = -1;
  ctx.bookDepth = -1;
  ctx.progressDepth = -1;
  ctx.progressEntryDepth = -1;
  ctx.errorCode = 0;
  ctx.currentType = 0;
  ctx.currentEpubComics = false;
  ctx.inBooks = false;
  ctx.inBook = false;
  ctx.inProgress = false;
  ctx.inProgressEntry = false;
  ctx.rootClosed = false;
  ctx.writeFailed = false;
  ctx.progress.clear();
  ctx.currentProgress = ShelfProgressEntry{};
  ctx.currentProgressBookId[0] = '\0';
  ctx.cloud.abort();
  // Best effort: without the cache an open asks the cloud instead.
  ctx.cloudActive = ctx.cloud.begin();
  ctx.parser->reset();
  return true;
}

bool feedShelf(void* raw, const uint8_t* data, const size_t len) {
  auto& ctx = *static_cast<ShelfJsonContext*>(raw);
  ctx.parser->feed(reinterpret_cast<const char*>(data), len);
  return !ctx.parser->hasError() && !ctx.writeFailed;
}

// Folds the response's separate bookProgress array back into the shelf records
// it describes. Runs once per sync over a file that was just written, so a
// linear scan is cheap; a failure here only costs the progress figures, never
// the shelf itself.
void applyShelfProgress(const std::vector<ShelfProgressEntry>& progress) {
  if (progress.empty()) return;
  bobo::storage::File file;
  uint32_t count = 0;
  if (!WeReadStore::openShelfForUpdate(file, count)) {
    LOG_ERR("WR", "shelf progress merge skipped: shelf not writable");
    return;
  }
  uint32_t merged = 0;
  for (uint32_t i = 0; i < count; ++i) {
    WeReadStore::ShelfRecord record;
    if (!WeReadStore::readShelfRecord(file, i, record)) continue;
    const uint32_t hash = WeReadProtocol::hashAppId(record.bookId, strlen(record.bookId));
    for (const auto& entry : progress) {
      if (entry.bookIdHash != hash) continue;
      record.progressPerMille = entry.progressPerMille;
      record.readingTimeSec = entry.readingTimeSec;
      if (WeReadStore::updateShelfRecord(file, count, i, record)) ++merged;
      break;
    }
  }
  file.close();
  LOG_INF("WR", "shelf progress merged: %u of %u entries", static_cast<unsigned>(merged),
          static_cast<unsigned>(progress.size()));
}

}  // namespace

Error Operation::syncShelfOnce() {
  const uint32_t startedAt = bobo::time::millis();
  ShelfJsonContext context;
  StreamingJsonParser parser(shelfCallbacks(&context));
  context.parser = &parser;
  ResponseSink sink{&context, resetShelf, feedShelf, noOpFinish, Error::Protocol};
  const Error error = apiRequest("GET", "/shelf/sync?onlyBookid=0&synckey=0&lectureSynckey=0", nullptr, 0, sink);
  if (error != Error::Ok) {
    context.writer.abort();
    context.cloud.abort();
    return error;
  }
  if (context.errorCode == -2012) {
    context.writer.abort();
    context.cloud.abort();
    return Error::SessionExpired;
  }
  if (responseStatus_ != 200 || context.errorCode != 0 || !context.rootClosed || parser.hasError() ||
      context.writeFailed) {
    context.writer.abort();
    context.cloud.abort();
    return Error::Protocol;
  }
  const uint32_t recordCount = context.writer.count();
  if (!context.writer.finish()) {
    context.cloud.abort();
    return Error::SdCard;
  }
  if (!context.cloudActive || !context.cloud.finish()) {
    context.cloud.abort();
    LOG_ERR("WR", "cloud position cache not updated");
  }
  applyShelfProgress(context.progress);
  progressCompleted_ = recordCount;
  progressTotal_ = 0;
  LOG_INF("WR", "Shelf download complete: books=%u ms=%u", static_cast<unsigned>(recordCount),
          static_cast<unsigned>(bobo::time::millis() - startedAt));
  logMemory("shelf parsed");
  return Error::Ok;
}

Error Operation::organizeShelfOnce() {
  const uint32_t startedAt = bobo::time::millis();
  switch (WeReadStore::sortShelfByRecent()) {
    case WeReadStore::ShelfSortResult::Ok:
      break;
    case WeReadStore::ShelfSortResult::Degraded:
      LOG_INF("WR", "Shelf organized with large-shelf fallback");
      break;
    case WeReadStore::ShelfSortResult::StorageError:
      return Error::SdCard;
  }
  LOG_INF("WR", "Shelf organize complete: ms=%u", static_cast<unsigned>(bobo::time::millis() - startedAt));
  logMemory("shelf organized");
  return Error::Ok;
}

}  // namespace WeReadClient

#endif
