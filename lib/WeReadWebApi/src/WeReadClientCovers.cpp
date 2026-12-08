#include "WeReadClient.h"
#include <bobo/time.h>
#ifdef ENABLE_CHINESE_VERSION

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <Memory.h>
#include <PngToBmpConverter.h>
#include <Utf8.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "../../../src/activities/weread/WeReadSkillClient.h"
#include "WeReadClientInternal.h"

namespace WeReadClient {

bool Operation::loadShelfCoverBook(ShelfCoverAction& action) {
  WeReadStore::ShelfRecord shelf;
  if (!indexFile_.isOpen() || workCursor_ >= workCount_ ||
      !WeReadStore::readShelfRecord(indexFile_, workCursor_, shelf)) {
    return false;
  }
  book_ = WeReadStore::bookRecord(shelf);
  if (shelfCoverUrl_) shelfCoverUrl_[0] = '\0';

  bookDir_ = WeReadStore::bookDirectory(book_.bookId);
  url_[0] = '\0';
  const bool hasCurrentBmp = bobo::storage::exists(WeReadStore::coverPath(bookDir_).c_str());
  coverType_ = hasCurrentBmp ? WeReadProtocol::ImageType::None : findCoverSource(bookDir_, outputPath_);
  const bool hasSource = coverType_ != WeReadProtocol::ImageType::None;
  WeReadStore::BookDetailHeader cached;
  bobo::storage::File detail;
  const bool hasDetail = WeReadStore::openBookDetail(bookDir_, cached, detail);
  if (detail.isOpen()) detail.close();
  bool hasUrl = false;
  if (!hasCurrentBmp && !hasSource) {
    coverType_ = selectCoverUrl(hasDetail ? cached.coverUrl : "", shelf.coverUrl, url_, sizeof(url_));
    hasUrl = url_[0] != '\0';
  }
  action = shelfCoverAction(hasDetail, hasCurrentBmp, hasSource, hasUrl);
  return true;
}

void Operation::beginShelfCoverPass(const ProgressStage stage) {
  workCursor_ = 0;
  progressStage_ = stage;
  progressCompleted_ = 0;
  progressTotal_ = workCount_;
  workCompleted_ = 0;
  workCached_ = 0;
  workSkipped_ = 0;
  requestAttempt_ = 0;
  nextActionAt_ = 0;
  coverAttempts_ = 0;
  coverRedirects_ = 0;
  coverState_ = WeReadStore::ImageWorkState::Pending;
  imageHost_[0] = '\0';
  coverType_ = WeReadProtocol::ImageType::None;
  url_[0] = '\0';
  workStartedAt_ = bobo::time::millis();
  bookSession_.clearStats();
  phase_ = Phase::ShelfCovers;
}

void Operation::advanceShelfCoverItem() {
  ++workCursor_;
  progressCompleted_ = workCursor_;
  requestAttempt_ = 0;
  nextActionAt_ = 0;
  coverAttempts_ = 0;
  coverRedirects_ = 0;
  coverState_ = WeReadStore::ImageWorkState::Pending;
  coverType_ = WeReadProtocol::ImageType::None;
  url_[0] = '\0';
}

void Operation::skipRemainingShelfCoverItems() {
  workSkipped_ += remainingShelfCoverItems(workCursor_, workCount_);
  workCursor_ = workCount_;
  progressCompleted_ = progressTotal_;
}

void Operation::logShelfCoverPass(const char* stage) const {
  LOG_INF("WR", "shelf covers: stage=%s ms=%lu total=%u complete=%u cached=%u skipped=%u tlsNew=%u tlsReused=%u",
          stage ? stage : "?", bobo::time::millis() - workStartedAt_, static_cast<unsigned>(workCount_),
          static_cast<unsigned>(workCompleted_), static_cast<unsigned>(workCached_),
          static_cast<unsigned>(workSkipped_), static_cast<unsigned>(bookSession_.newConnections()),
          static_cast<unsigned>(bookSession_.reusedRequests()));
}

Operation::Event Operation::stepShelfCovers() {
  if (workCursor_ >= workCount_) {
    switch (shelfCoverPassAction(progressStage_)) {
      case ShelfCoverPassAction::StartSources:
        logShelfCoverPass("details");
        bookSession_.reset();
        beginShelfCoverPass(ProgressStage::Images);
        return Event::None;
      case ShelfCoverPassAction::StartThumbnails:
        logShelfCoverPass("sources");
        bookSession_.reset();
        beginShelfCoverPass(ProgressStage::Packaging);
        return Event::None;
      case ShelfCoverPassAction::Complete:
        logShelfCoverPass("thumbnails");
        if (indexFile_.isOpen()) indexFile_.close();
        phase_ = Phase::Complete;
        logJobComplete();
        return Event::Complete;
      case ShelfCoverPassAction::Invalid:
        return fail(Error::Protocol);
    }
  }

  switch (progressStage_) {
    case ProgressStage::Preparing: {
      if (!WeReadHttpClient::networkReady()) {
        skipRemainingShelfCoverItems();
        return Event::None;
      }

      ShelfCoverAction action;
      if (!loadShelfCoverBook(action)) return fail(Error::SdCard);
      switch (action) {
        case ShelfCoverAction::Complete:
        case ShelfCoverAction::ConvertSource:
        case ShelfCoverAction::FetchSource:
          ++workCached_;
          advanceShelfCoverItem();
          return Event::None;
        case ShelfCoverAction::FetchDetail:
          break;
      }

      if (!WeReadStore::ensureRoot() || !bobo::storage::ensureDirectoryExists(bookDir_.c_str())) {
        return fail(Error::SdCard);
      }
      const Error error = fetchDetailOnce();
      switch (error) {
        case Error::Ok:
          requestSucceeded();
          ++workCompleted_;
          advanceShelfCoverItem();
          return Event::None;
        case Error::SessionExpired:
          return reauthenticate(shelfCoverResumePhase());
        case Error::Network:
          if (requestAttempt_ < kMaxRequestAttempts - 1) {
            ++requestAttempt_;
            nextActionAt_ = bobo::time::millis() + kNetworkRetryBaseMs * requestAttempt_;
            return Event::None;
          }
          break;
        case Error::Cancelled:
          return cancelNow();
        case Error::SdCard:
        case Error::OutOfMemory:
        case Error::LoginFailed:
          return fail(error);
        case Error::Protocol:
        case Error::Integrity:
        case Error::Unavailable:
        case Error::Clock:
        case Error::WholeBookOnly:
        case Error::PaymentRequired:
          break;
      }
      cleanupDetailTransient(bookDir_);
      ++workSkipped_;
      advanceShelfCoverItem();
      return Event::None;
    }

    case ProgressStage::Images: {
      if (!WeReadHttpClient::networkReady()) {
        skipRemainingShelfCoverItems();
        return Event::None;
      }

      if (!url_[0]) {
        ShelfCoverAction action;
        if (!loadShelfCoverBook(action)) return fail(Error::SdCard);
        switch (action) {
          case ShelfCoverAction::Complete:
          case ShelfCoverAction::ConvertSource:
            ++workCached_;
            advanceShelfCoverItem();
            return Event::None;
          case ShelfCoverAction::FetchDetail:
            ++workSkipped_;
            advanceShelfCoverItem();
            return Event::None;
          case ShelfCoverAction::FetchSource:
            break;
        }
      }

      CoverWorkResult result;
      const Error error = fetchCoverSource(result);
      switch (error) {
        case Error::Ok:
          break;
        case Error::Cancelled:
          return cancelNow();
        case Error::SdCard:
        case Error::OutOfMemory:
        case Error::LoginFailed:
        case Error::SessionExpired:
          return fail(error);
        case Error::Network:
        case Error::Protocol:
        case Error::Integrity:
        case Error::Unavailable:
        case Error::Clock:
        case Error::WholeBookOnly:
        case Error::PaymentRequired:
          ++workSkipped_;
          advanceShelfCoverItem();
          return Event::None;
      }
      switch (result) {
        case CoverWorkResult::Pending:
          return Event::None;
        case CoverWorkResult::Complete:
          ++workCompleted_;
          advanceShelfCoverItem();
          return Event::None;
        case CoverWorkResult::Skipped:
          ++workSkipped_;
          advanceShelfCoverItem();
          return Event::None;
      }
      return fail(Error::Protocol);
    }

    case ProgressStage::Packaging: {
      ShelfCoverAction action;
      if (!loadShelfCoverBook(action)) return fail(Error::SdCard);
      switch (action) {
        case ShelfCoverAction::Complete:
          ++workCached_;
          advanceShelfCoverItem();
          return Event::None;
        case ShelfCoverAction::FetchDetail:
        case ShelfCoverAction::FetchSource:
          ++workSkipped_;
          advanceShelfCoverItem();
          return Event::None;
        case ShelfCoverAction::ConvertSource:
          break;
      }

      bool converted = false;
      const Error error = convertCoverSource(converted);
      if (error != Error::Ok) return fail(error);
      if (converted) {
        ++workCompleted_;
      } else {
        ++workSkipped_;
      }
      advanceShelfCoverItem();
      return Event::None;
    }

    case ProgressStage::Chapters:
      return fail(Error::Protocol);
  }
  return fail(Error::Protocol);
}

Error Operation::fetchDetailOnce() {
  auto header = makeUniqueNoThrow<WeReadStore::BookDetailHeader>();
  if (!header) return Error::OutOfMemory;
  // The book's info through BoBo Cloud: one line of POST books.
  WeReadSkill::BookExtra book;
  const bool fetched = WeReadSkill::Client::getInstance().fetchBooks(
                           {book_.bookId}, true, false,
                           [&book](WeReadSkill::BookExtra& extra) { book = std::move(extra); }) &&
                       book.info;
  utf8CopyTruncated(header->title, sizeof(header->title), book.title.empty() ? book_.title : book.title.c_str());
  utf8CopyTruncated(header->author, sizeof(header->author),
                    book.author.empty() ? book_.author : book.author.c_str());
  snprintf(header->coverUrl, sizeof(header->coverUrl), "%s",
           book.cover.empty() ? (shelfCoverUrl_ ? shelfCoverUrl_.get() : "") : book.cover.c_str());
  header->newRating = std::clamp(book.rating, 0, 1000);
  if (!fetched && !header->title[0]) return Error::Unavailable;
  WeReadStore::BookDetailWriter writer;
  if (!writer.begin(bookDir_) ||
      !writer.appendIntro(reinterpret_cast<const uint8_t*>(book.intro.data()), book.intro.size()) ||
      !writer.finish(*header))
    return Error::SdCard;
  coverType_ = selectCoverUrl(header->coverUrl, shelfCoverUrl_ ? shelfCoverUrl_.get() : "", url_, sizeof(url_));
  return Error::Ok;
}

Error Operation::fetchCoverSource(CoverWorkResult& workResult) {
  workResult = CoverWorkResult::Skipped;
  if (coverType_ == WeReadProtocol::ImageType::None || !url_[0]) {
    return Error::Ok;
  }

  const bool detectType = coverType_ == WeReadProtocol::ImageType::Detect;
  WeReadStore::ImageRecord image;
  const char* href = coverSourceName(detectType ? WeReadProtocol::ImageType::Jpeg : coverType_);
  memcpy(image.href, href, strlen(href) + 1);
  memcpy(image.url, url_, strlen(url_) + 1);
  if (!WeReadHttpClient::extractHttpsHost(image.url, imageHost_, sizeof(imageHost_))) {
    return Error::Ok;
  }

  // Shelf-provided URLs skip detail fetching, which normally creates this directory.
  if (!WeReadStore::ensureRoot() || !bobo::storage::ensureDirectoryExists(bookDir_.c_str())) {
    LOG_ERR("WR", "Failed to create cover cache directory: %s", bookDir_.c_str());
    return Error::SdCard;
  }

  WeReadProtocol::ImageType detectedType = WeReadProtocol::ImageType::None;
  const Error error =
      requestImage(image, coverState_, coverAttempts_, coverRedirects_, false, detectType ? &detectedType : nullptr);
  if (image.url[0]) memcpy(url_, image.url, strlen(image.url) + 1);
  if (error != Error::Ok) return error;
  if (coverState_ == WeReadStore::ImageWorkState::Complete && detectType) {
    if (detectedType == WeReadProtocol::ImageType::None) return Error::Protocol;
    coverType_ = detectedType;
  }

  switch (coverState_) {
    case WeReadStore::ImageWorkState::Pending:
      workResult = CoverWorkResult::Pending;
      return Error::Ok;
    case WeReadStore::ImageWorkState::Skipped:
      workResult = CoverWorkResult::Skipped;
      return Error::Ok;
    case WeReadStore::ImageWorkState::Complete:
      workResult = CoverWorkResult::Complete;
      return Error::Ok;
  }
  return Error::Protocol;
}

Error Operation::convertCoverSource(bool& converted) {
  converted = false;
  const std::string source = bookDir_ + "/" + coverSourceName(coverType_);
  const std::string final = WeReadStore::coverPath(bookDir_);
  const std::string part = final + ".part";
  removeIfExists(part);

  bobo::storage::File input;
  bobo::storage::File output;
  if (!bobo::storage::openFileForRead("WR", source, input) || !bobo::storage::openFileForWrite("WR", part, output)) {
    if (input.isOpen()) input.close();
    if (output.isOpen()) output.close();
    removeIfExists(part);
    removeIfExists(source);
    return Error::Ok;
  }
  converted = coverType_ == WeReadProtocol::ImageType::Png
                  ? PngToBmpConverter::pngFileToBmpStreamWithSize(input, output, WeReadStore::kCoverThumbWidth,
                                                                  WeReadStore::kCoverThumbHeight)
                  : JpegToBmpConverter::jpegFileToBmpStreamWithSize(input, output, WeReadStore::kCoverThumbWidth,
                                                                    WeReadStore::kCoverThumbHeight);
  input.close();
  output.close();
  if (!converted) {
    bobo::storage::remove(part.c_str());
    bobo::storage::remove(source.c_str());
    return Error::Ok;
  }
  if (!WeReadStore::atomicReplace(part, final)) return Error::SdCard;
  // A thumbnail cached at the previous panel's size is superseded now.
  removeIfExists(WeReadStore::legacyCoverPath(bookDir_));
  const std::string alternate =
      bookDir_ + "/" +
      coverSourceName(coverType_ == WeReadProtocol::ImageType::Png ? WeReadProtocol::ImageType::Jpeg
                                                                   : WeReadProtocol::ImageType::Png);
  if (bobo::storage::exists(alternate.c_str()) && !bobo::storage::remove(alternate.c_str())) return Error::SdCard;
  return Error::Ok;
}

}  // namespace WeReadClient

#endif
