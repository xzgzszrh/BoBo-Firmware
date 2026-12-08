#include "WeReadClient.h"
#include <bobo/time.h>
#ifdef ENABLE_CHINESE_VERSION

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <Logging.h>
#include <Memory.h>
#include <StreamingJsonParser.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "WeReadArchive.h"
#include "WeReadArchiveManifest.h"
#include "WeReadArchiveTar.h"
#include "WeReadClientInternal.h"
#include "WeReadCrypto.h"
#include "WeReadMultipart.h"

namespace WeReadClient {
namespace {

enum class TocField : uint8_t { None, Chapters, ChapterUid, Title, WordCount, ChapterIdx, Paid, ErrorCode };

struct TocJsonContext {
  StreamingJsonParser* parser = nullptr;
  WeReadStore::IndexWriter writer;
  WeReadStore::TocRecord current;
  std::string path;
  TocField field = TocField::None;
  int depth = 0;
  int chaptersDepth = -1;
  int chapterDepth = -1;
  int errorCode = 0;
  bool inChapters = false;
  bool inChapter = false;
  bool rootClosed = false;
  bool writeFailed = false;
};

void tocKey(void* raw, const char* key, size_t) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  if (strcmp(key, "updated") == 0 || strcmp(key, "chapterInfos") == 0) {
    ctx.field = TocField::Chapters;
  } else if (strcmp(key, "chapterUid") == 0) {
    ctx.field = TocField::ChapterUid;
  } else if (strcmp(key, "title") == 0) {
    ctx.field = TocField::Title;
  } else if (strcmp(key, "wordCount") == 0) {
    ctx.field = TocField::WordCount;
  } else if (strcmp(key, "chapterIdx") == 0) {
    ctx.field = TocField::ChapterIdx;
  } else if (strcmp(key, "paid") == 0) {
    ctx.field = TocField::Paid;
  } else if (strcmp(key, "errcode") == 0 || strcmp(key, "errCode") == 0) {
    ctx.field = TocField::ErrorCode;
  } else {
    ctx.field = TocField::None;
  }
}

void tocValue(void* raw, const char* value, const size_t len) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  if (ctx.inChapter && ctx.depth == ctx.chapterDepth) {
    switch (ctx.field) {
      case TocField::ChapterUid:
        copyDecoded(value, len, ctx.current.chapterUid, sizeof(ctx.current.chapterUid));
        break;
      case TocField::Title:
        copyDecoded(value, len, ctx.current.title, sizeof(ctx.current.title));
        break;
      case TocField::WordCount:
        ctx.current.wordCount = WeReadProtocol::parseUint32OrZero(value, len);
        break;
      case TocField::ChapterIdx:
        ctx.current.chapterIdx = static_cast<uint32_t>(strtoul(value, nullptr, 10));
        break;
      case TocField::Paid:
        ctx.current.paid = static_cast<uint8_t>(atoi(value) != 0);
        break;
      case TocField::None:
      case TocField::Chapters:
      case TocField::ErrorCode:
        break;
    }
  }
  if (ctx.field == TocField::ErrorCode) ctx.errorCode = atoi(value);
  ctx.field = TocField::None;
}

void tocBool(void* raw, const bool value) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  if (ctx.inChapter && ctx.field == TocField::Paid) ctx.current.paid = static_cast<uint8_t>(value);
  ctx.field = TocField::None;
}

void tocObjectStart(void* raw) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  ++ctx.depth;
  if (ctx.inChapters && ctx.depth == ctx.chaptersDepth + 1) {
    memset(&ctx.current, 0, sizeof(ctx.current));
    ctx.chapterDepth = ctx.depth;
    ctx.inChapter = true;
  }
  ctx.field = TocField::None;
}

void tocObjectEnd(void* raw) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  if (ctx.inChapter && ctx.depth == ctx.chapterDepth) {
    if (ctx.current.chapterUid[0] && !ctx.writer.append(&ctx.current)) ctx.writeFailed = true;
    ctx.inChapter = false;
    ctx.chapterDepth = -1;
  }
  if (ctx.depth == 1) ctx.rootClosed = true;
  if (ctx.depth > 0) --ctx.depth;
  ctx.field = TocField::None;
}

void tocArrayStart(void* raw) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  ++ctx.depth;
  if (ctx.field == TocField::Chapters && !ctx.inChapters) {
    ctx.inChapters = true;
    ctx.chaptersDepth = ctx.depth;
  }
  ctx.field = TocField::None;
}

void tocArrayEnd(void* raw) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  if (ctx.inChapters && ctx.depth == ctx.chaptersDepth) {
    ctx.inChapters = false;
    ctx.chaptersDepth = -1;
  }
  if (ctx.depth > 0) --ctx.depth;
  ctx.field = TocField::None;
}

JsonCallbacks tocCallbacks(TocJsonContext* ctx) {
  return {ctx,          tocKey,        tocValue,    tocValue, tocBool, nullptr, tocObjectStart,
          tocObjectEnd, tocArrayStart, tocArrayEnd, nullptr};
}

bool resetToc(void* raw) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  ctx.writer.abort();
  if (!ctx.writer.begin(ctx.path, WeReadStore::kTocMagic, sizeof(WeReadStore::TocRecord))) return false;
  memset(&ctx.current, 0, sizeof(ctx.current));
  ctx.field = TocField::None;
  ctx.depth = 0;
  ctx.chaptersDepth = -1;
  ctx.chapterDepth = -1;
  ctx.errorCode = 0;
  ctx.inChapters = false;
  ctx.inChapter = false;
  ctx.rootClosed = false;
  ctx.writeFailed = false;
  ctx.parser->reset();
  return true;
}

bool feedToc(void* raw, const uint8_t* data, const size_t len) {
  auto& ctx = *static_cast<TocJsonContext*>(raw);
  ctx.parser->feed(reinterpret_cast<const char*>(data), len);
  return !ctx.parser->hasError() && !ctx.writeFailed;
}

}  // namespace

Error Operation::fetchTocOnce() {
  TocJsonContext context;
  context.path = tocPath_;
  StreamingJsonParser parser(tocCallbacks(&context));
  context.parser = &parser;
  ResponseSink sink{&context, resetToc, feedToc, noOpFinish, Error::Protocol};
  const int bodySize = snprintf(reinterpret_cast<char*>(ioBuffer_), sizeof(ioBuffer_),
                                "{\"bookIds\":[\"%s\"],\"synckeys\":[0],\"updateTimes\":[0]}", book_.bookId);
  if (bodySize <= 0 || static_cast<size_t>(bodySize) >= sizeof(ioBuffer_)) return Error::Protocol;
  const Error error =
      apiRequest("POST", "/book/chapterInfos", ioBuffer_, static_cast<size_t>(bodySize), sink, &bookSession_);
  if (error != Error::Ok) {
    context.writer.abort();
    return error;
  }
  if (context.errorCode == -2012) {
    context.writer.abort();
    return Error::SessionExpired;
  }
  if (responseStatus_ != 200 || context.errorCode != 0 || !context.rootClosed || parser.hasError() ||
      context.writeFailed || context.writer.count() == 0) {
    context.writer.abort();
    return Error::Protocol;
  }
  return context.writer.finish() ? Error::Ok : Error::SdCard;
}

void Operation::startDownloadMetrics() { downloadStartedAt_ = bobo::time::millis(); }

void Operation::logDownloadMetrics(const char* result) const {
  if (downloadStartedAt_ == 0) return;
  LOG_INF("WR", "download performance: result=%s pipelineTotalMs=%lu", result, bobo::time::millis() - downloadStartedAt_);
}

// ---------------------------------------------------------------------------
// Batch download helpers
// ---------------------------------------------------------------------------

namespace {

constexpr uint32_t kBatchSize = 50;

// <bookDir>/batch_NNNN.zip
std::string batchArchivePath(const std::string& bookDir, const uint32_t batchIndex) {
  char name[32];
  snprintf(name, sizeof(name), "/batch_%04u.zip", static_cast<unsigned>(batchIndex));
  return bookDir + name;
}

// Builds a comma-separated list of up to kBatchSize chapterUid values starting
// at firstChapterIndex_ + batchIndex_ * kBatchSize.  Returns the number of
// chapters in this batch, or 0 on error.
uint32_t buildBatchChapterList(bobo::storage::File& tocFile, uint32_t chapterCount, uint32_t batchFirst, char* out,
                               size_t outSize) {
  uint32_t count = 0;
  size_t pos = 0;
  for (uint32_t i = batchFirst; i < chapterCount && count < kBatchSize; ++i) {
    WeReadStore::TocRecord rec;
    if (!WeReadStore::readTocRecord(tocFile, i, rec)) return 0;
    const int wrote = count == 0 ? snprintf(out + pos, outSize - pos, "%s", rec.chapterUid)
                                 : snprintf(out + pos, outSize - pos, ",%s", rec.chapterUid);
    if (wrote <= 0 || pos + static_cast<size_t>(wrote) >= outSize) return 0;
    pos += static_cast<size_t>(wrote);
    ++count;
  }
  return count;
}

}  // namespace

Error Operation::fetchBatchOnce() {
  if (!session_.valid()) return Error::SessionExpired;

  // Build the chapter list for this batch.
  const uint32_t batchFirst = firstChapterIndex_ + batchIndex_ * kBatchSize;
  if (batchFirst > lastChapterIndex_) return Error::Protocol;

  // The chapter list and URL stay on the stack: ioBuffer_ is the response read buffer.
  char chapterList[512];
  const uint32_t inBatch =
      buildBatchChapterList(indexFile_, lastChapterIndex_ + 1, batchFirst, chapterList, sizeof(chapterList));
  if (inBatch == 0) return Error::Protocol;
  batchCached_ = true;
  for (uint32_t i = 0; i < inBatch && batchCached_; ++i)
    batchCached_ = WeReadStore::isPrivateChapterDownloaded(book_.bookId, batchFirst + i);
  if (batchCached_) return Error::Ok;

  char batchUrl[1024];
  const int urlLen = snprintf(batchUrl, sizeof(batchUrl),
                              "%s/book/chapterdownload?bookId=%s&chapters=%s"
                              "&pf=wechat_wx-2001-android-100-weread"
                              "&zoneId=1&bookVersion=%u&bookType=%s&release=1&stopAutoPayWhenBNE=1",
                              kApiHost, book_.bookId, chapterList, static_cast<unsigned>(book_.bookVersion),
                              nativeTextFormat_ ? "txt" : "epub");
  if (urlLen <= 0 || static_cast<size_t>(urlLen) >= sizeof(batchUrl)) return Error::Protocol;
  LOG_INF("WR", "Native download: book=%s version=%u format=%s chapters=%u/%u", book_.bookId, book_.bookVersion,
          nativeTextFormat_ ? "txt" : "epub", inBatch, chapterCount_);

  const std::string batchFinal = batchArchivePath(bookDir_, batchIndex_);
  const std::string partPath = batchFinal + ".part";
  removeIfExists(partPath);

  bobo::storage::File archiveFile;
  if (!bobo::storage::openFileForWrite("WR", partPath, archiveFile)) return Error::SdCard;

  batchEncryptKey_[0] = '\0';

  WeReadHttpClient::Header headers[kMaxApiHeaders] = {};
  size_t headerCount = 0;
  if (!prepareApiHeaders(headers, headerCount, "application/zip, application/octet-stream, */*", false)) {
    return Error::Protocol;
  }

  WeReadHttpClient::RequestOptions options;
  options.method = "GET";
  options.headers = headers;
  options.headerCount = headerCount;
  options.timeoutMs = kRequestTimeoutMs;
  options.readBuffer = ioBuffer_;
  options.readBufferSize = sizeof(ioBuffer_);

  bool cookiesOk = true;
  bool writeFailed = false;
  uint64_t bytesReceived = 0;

  const auto onData = [&archiveFile, &writeFailed, &bytesReceived](const uint8_t* data, const size_t len) {
    if (writeFailed) return false;
    if (archiveFile.write(data, len) != static_cast<int>(len)) {
      writeFailed = true;
      return false;
    }
    bytesReceived += len;
    return true;
  };

  const auto onHeader = [this, &cookiesOk](const char* name, const char* value) {
    cookiesOk = absorbSetCookie(name, value, cookie_, sizeof(cookie_)) && cookiesOk;
    if (equalsIgnoreCase(name, "encryptkey") && value) {
      strncpy(batchEncryptKey_, value, sizeof(batchEncryptKey_) - 1);
      batchEncryptKey_[sizeof(batchEncryptKey_) - 1] = '\0';
    }
  };

  const auto result = WeReadHttpClient::request(bookSession_, batchUrl, options, onData, onHeader, responseStatus_);
  archiveFile.flush();
  archiveFile.close();

  if (result != WeReadHttpClient::Result::Ok && result != WeReadHttpClient::Result::Aborted) {
    bobo::storage::remove(partPath.c_str());
    return Error::Network;
  }
  if (writeFailed) {
    bobo::storage::remove(partPath.c_str());
    return Error::SdCard;
  }
  if (responseStatus_ == 401 || responseStatus_ == 403) {
    bobo::storage::remove(partPath.c_str());
    return responseStatus_ == 401 ? Error::SessionExpired : Error::Unavailable;
  }
  // 402 (errcode -2223, with a preview of the chapter): the account may not read
  // these chapters (a paid book, or one for members). Not a failure to retry.
  if (responseStatus_ == 402) {
    bobo::storage::remove(partPath.c_str());
    LOG_INF("WR", "batch needs a purchase or membership: status=402");
    return Error::PaymentRequired;
  }
  bool plainTar = false;
  if (nativeTextFormat_ && responseStatus_ == 200 && !batchEncryptKey_[0]) {
    bobo::storage::File probe;
    WeReadArchive::TarEntry entry;
    plainTar = bobo::storage::openFileForRead("WR", partPath, probe) && probe.read(ioBuffer_, 512) == 512 &&
               WeReadArchive::parseTarHeader(ioBuffer_, 512, entry) && !entry.end;
  }
  if (responseStatus_ != 200 || bytesReceived == 0 || (!batchEncryptKey_[0] && !plainTar)) {
    bobo::storage::File errFile;
    if (bobo::storage::openFileForRead("WR", partPath, errFile)) {
      const int r = errFile.read(ioBuffer_, sizeof(ioBuffer_) - 1);
      if (r > 0) {
        ioBuffer_[r] = '\0';
        LOG_ERR("WR", "batch err body: %.160s", reinterpret_cast<const char*>(ioBuffer_));
        JsonDocument response;
        if (versionRecoveryAttempts_ < 2 && deserializeJson(response, ioBuffer_, r) == DeserializationError::Ok &&
            response["errcode"].as<int>() == -2063 && response["info"]["bookVersion"].is<uint32_t>()) {
          const uint32_t version = response["info"]["bookVersion"].as<uint32_t>();
          if (version != book_.bookVersion || (version == 0 && !nativeTextFormat_)) {
            if (version == book_.bookVersion) nativeTextFormat_ = true;
            book_.bookVersion = version;
            ++versionRecoveryAttempts_;
            batchRetryReady_ = true;
          }
        }
      }
      errFile.close();
    }
    LOG_INF("WR", "batch fetch failed: status=%d bytes=%llu encryptKey=%s", responseStatus_,
            static_cast<unsigned long long>(bytesReceived), batchEncryptKey_[0] ? "present" : "(empty)");
    bobo::storage::remove(partPath.c_str());
    return Error::Protocol;
  }
  if (!WeReadStore::atomicReplace(partPath, batchFinal)) {
    bobo::storage::remove(partPath.c_str());
    return Error::SdCard;
  }
  if (nativeTextFormat_) {
    const std::string marker = bookDir_ + "/native-txt";
    if (!bobo::storage::exists(marker.c_str())) bobo::storage::writeFile(marker.c_str(), "1");
  }
  LOG_INF("WR", "batch %u fetched: status=%d bytes=%llu chapters=%u", static_cast<unsigned>(batchIndex_),
          responseStatus_, static_cast<unsigned long long>(bytesReceived), static_cast<unsigned>(inBatch));
  return cookiesOk ? Error::Ok : Error::Protocol;
}

Operation::Event Operation::extractBatchOnce() {
  if (batchCached_) {
    const uint32_t first = firstChapterIndex_ + batchIndex_ * kBatchSize;
    LOG_DBG("WR", "Reusing private batch at chapter %u", first);
    return advanceBatch(std::min(kBatchSize, lastChapterIndex_ - first + 1));
  }
  const std::string batchPath = batchArchivePath(bookDir_, batchIndex_);

  // Decrypt the archive password from the response header.
  char password[32] = {};
  if (batchEncryptKey_[0] &&
      !WeReadCrypto::decryptEncryptKey(batchEncryptKey_, session_.vid, password, sizeof(password))) {
    LOG_ERR("WR", "batch %u: encryptKey decrypt failed", static_cast<unsigned>(batchIndex_));
    bobo::storage::remove(batchPath.c_str());
    return fail(Error::Integrity);
  }

  const uint32_t batchFirst = firstChapterIndex_ + batchIndex_ * kBatchSize;
  const uint32_t batchLast = std::min(batchFirst + kBatchSize - 1, lastChapterIndex_);

  // Read this archive's own manifest first; entry ordering is not contractual.
  std::string manifestPath = bookDir_ + "/info.txt";
  removeIfExists(manifestPath);
  WeReadArchive::Extractor extractor;
  auto manifestRoute = [](void* ctx, const char* name, uint32_t size, std::string& destination) {
    if (strcmp(name, "info.txt") || size > 512 * 1024) return false;
    destination = *static_cast<const std::string*>(ctx);
    return true;
  };
  if (!extractor.extract(batchPath, password, manifestRoute, &manifestPath) || extractor.entriesWritten() != 1 ||
      extractor.entriesCorrupt())
    return fail(Error::Integrity);
  auto manifest = makeUniqueNoThrow<WeReadArchive::Manifest>(book_.bookId, nativeTextFormat_);
  auto toc = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!manifest || !toc) return fail(Error::OutOfMemory);
  manifest->count = batchLast - batchFirst + 1;
  for (size_t i = 0; i < manifest->count; ++i) {
    if (!WeReadStore::readTocRecord(indexFile_, batchFirst + i, *toc)) return fail(Error::SdCard);
    manifest->chapters[i].uid = strtoul(toc->chapterUid, nullptr, 10);
  }
  {
    bobo::storage::File file;
    if (!bobo::storage::openFileForRead("WR", manifestPath, file)) return fail(Error::SdCard);
    while (file.available()) {
      const int got = file.read(ioBuffer_, sizeof(ioBuffer_));
      if (got <= 0 || !manifest->feed(ioBuffer_, got)) return fail(Error::Integrity);
    }
  }
  if (!manifest->complete()) {
    LOG_ERR("WR", "Native manifest does not cover requested chapter UIDs");
    bobo::storage::File info;
    if (bobo::storage::openFileForRead("WR", manifestPath, info)) {
      const int got = info.read(ioBuffer_, 512);
      if (got > 0) LOG_INF("WR", "Manifest: %.*s", got, reinterpret_cast<const char*>(ioBuffer_));
    }
    return fail(Error::Integrity);
  }
  struct RouteCtx {
    const std::string& bookDir;
    WeReadArchive::Manifest& manifest;
    uint32_t first;
    unsigned written = 0;
    bool seen[WeReadArchive::Manifest::FILE_CAPACITY] = {}, duplicate = false;
  } ctx{bookDir_, *manifest, batchFirst};
  auto route = [](void* raw, const char* name, uint32_t, std::string& destination) {
    auto& ctx = *static_cast<RouteCtx*>(raw);
    const int slot = ctx.manifest.match(name);
    if (slot >= 0) {
      const int file = ctx.manifest.fileIndex(name);
      if (file < 0 || ctx.seen[file]) {
        ctx.duplicate = true;
        return false;
      }
      ctx.seen[file] = true;
      const auto base = WeReadStore::privateChapterPath(ctx.bookDir, ctx.first + slot);
      const auto& chapter = ctx.manifest.chapters[slot];
      destination = chapter.count == 1 ? base + ".native" : WeReadMultipart::partPath(base, file - chapter.first);
      return true;
    }
    const char* base = strrchr(name, '/');
    base = base ? base + 1 : name;
    const char* dot = strrchr(base, '.');
    if (dot && (!strcasecmp(dot, ".png") || !strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"))) {
      bobo::storage::ensureDirectoryExists((ctx.bookDir + "/images").c_str());
      destination = ctx.bookDir + "/images/" + base + ".bwc";
      return true;
    }
    return false;
  };
  auto written = [](void* raw, const char* name, const std::string&) {
    auto& ctx = *static_cast<RouteCtx*>(raw);
    const int slot = ctx.manifest.match(name);
    if (slot >= 0) ++ctx.written;
  };
  if (!extractor.extract(batchPath, password, route, &ctx, written) || ctx.duplicate ||
      ctx.written != manifest->fileCount || extractor.entriesCorrupt())
    return fail(Error::Integrity);
  // Publish only CRC-verified, completely mapped chapters. The marker makes
  // old guessed-index caches distinguishable from authoritative native data.
  for (uint32_t i = batchFirst; i <= batchLast; ++i) {
    const auto destination = WeReadStore::privateChapterPath(bookDir_, i);
    const auto parts = manifest->chapters[i - batchFirst].count;
    if (parts > 1 && !WeReadMultipart::assemble(destination, parts)) return fail(Error::Integrity);
    if (nativeTextFormat_ && !WeReadMultipart::normalizeText(destination + ".native")) return fail(Error::Integrity);
    bobo::storage::remove((destination + ".indexed").c_str());
    if (parts > 1) {
      if (!WeReadStore::atomicReplace(destination + ".raw.bwc.native", destination + ".raw.bwc"))
        return fail(Error::SdCard);
    } else {
      removeIfExists(destination + ".raw.bwc");
    }
    if (!WeReadStore::atomicReplace(destination + ".native", destination)) return fail(Error::SdCard);
    bobo::storage::File marker;
    if (!bobo::storage::openFileForWrite("WR", destination + ".indexed", marker)) return fail(Error::SdCard);
    const uint8_t version = 4;
    if (marker.write(&version, 1) != 1) return fail(Error::SdCard);
  }

  LOG_INF("WR", "batch %u extracted: written=%u skipped=%u corrupt=%u", static_cast<unsigned>(batchIndex_),
          static_cast<unsigned>(extractor.entriesWritten()), static_cast<unsigned>(extractor.entriesSkipped()),
          static_cast<unsigned>(extractor.entriesCorrupt()));

  // Clean up the raw archive immediately to reclaim SD space.
  bobo::storage::remove(batchPath.c_str());

  return advanceBatch(batchLast - batchFirst + 1);
}

Operation::Event Operation::advanceBatch(uint32_t chapters) {
  progressCompleted_ = std::min(progressTotal_, batchIndex_ * kBatchSize + chapters);
  ++batchIndex_;

  // If there are more chapters to download, go back for the next batch.
  const uint32_t nextBatchFirst = firstChapterIndex_ + batchIndex_ * kBatchSize;
  if (nextBatchFirst <= lastChapterIndex_) {
    phase_ = Phase::FetchBatch;
    return Event::ChapterComplete;
  }

  // All batches done — move to image packaging just like the per-chapter path.
  if (indexFile_.isOpen()) indexFile_.close();
  progressStage_ = ProgressStage::Preparing;
  progressCompleted_ = 0;
  progressTotal_ = 0;
  phase_ = Phase::PrepareImages;
  return Event::ChapterComplete;
}

}  // namespace WeReadClient

#endif
