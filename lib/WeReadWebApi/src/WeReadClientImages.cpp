#include "WeReadClient.h"
#include <bobo/time.h>
#ifdef ENABLE_CHINESE_VERSION

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <strings.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "WeReadClientInternal.h"
#include "WeReadPrivateCache.h"

namespace WeReadClient {
namespace {

struct FileSink {
  enum class Failure : uint8_t { None, SdCard, TooLarge, Cancelled };

  FileSink(const std::string& path, const size_t maxSize, const bool& cancelRequested)
      : path(path), maxSize(maxSize), cancelRequested(cancelRequested) {}

  bobo::storage::File file;
  const std::string& path;
  size_t size = 0;
  const size_t maxSize;
  const bool& cancelRequested;
  Failure failure = Failure::None;
  uint8_t prefix[8] = {};
  size_t prefixSize = 0;
};

bool resetFile(FileSink& sink) {
  if (sink.file.isOpen()) sink.file.close();
  removeIfExists(sink.path);
  sink.size = 0;
  sink.failure = FileSink::Failure::None;
  sink.prefixSize = 0;
  if (!bobo::storage::openFileForWrite("WR", sink.path, sink.file)) {
    LOG_ERR("WR", "Failed to open download file: %s", sink.path.c_str());
    return false;
  }
  return true;
}

bool writeFile(FileSink& sink, const uint8_t* data, const size_t len) {
  if (sink.cancelRequested) {
    sink.failure = FileSink::Failure::Cancelled;
    return false;
  }
  if (len > sink.maxSize - sink.size) {
    sink.failure = FileSink::Failure::TooLarge;
    return false;
  }
  const size_t prefixBytes = std::min(len, sizeof(sink.prefix) - sink.prefixSize);
  if (prefixBytes > 0) {
    memcpy(sink.prefix + sink.prefixSize, data, prefixBytes);
    sink.prefixSize += prefixBytes;
  }
  const size_t written = sink.file.write(data, len);
  if (written != len) {
    LOG_ERR("WR", "Download short write: path=%s written=%u expected=%u offset=%u", sink.path.c_str(),
            static_cast<unsigned>(written), static_cast<unsigned>(len), static_cast<unsigned>(sink.size));
    sink.failure = FileSink::Failure::SdCard;
    return false;
  }
  sink.size += len;
  return true;
}

bool isWereadUrl(const char* url) {
  WeReadHttpClient::HttpsUrlView parts;
  if (!WeReadHttpClient::parseHttpsUrl(url, parts)) return false;
  static constexpr char kDomain[] = "weread.qq.com";
  const size_t domainLength = sizeof(kDomain) - 1;
  if (parts.hostLength == domainLength) {
    return strncasecmp(parts.host, kDomain, domainLength) == 0;
  }
  return parts.hostLength > domainLength && parts.host[parts.hostLength - domainLength - 1] == '.' &&
         strncasecmp(parts.host + parts.hostLength - domainLength, kDomain, domainLength) == 0;
}

bool resolveRedirectUrl(const char* current, const char* location, char* output, const size_t outputSize) {
  while (std::isspace(static_cast<unsigned char>(*location))) ++location;
  const char* end = location + strlen(location);
  while (end > location && std::isspace(static_cast<unsigned char>(end[-1]))) --end;
  const char* fragment = static_cast<const char*>(memchr(location, '#', static_cast<size_t>(end - location)));
  if (fragment) end = fragment;
  if (end == location) return false;

  int written = -1;
  if (static_cast<size_t>(end - location) >= 8 && strncmp(location, "https://", 8) == 0) {
    if (static_cast<size_t>(end - location) >= outputSize) return false;
    memcpy(output, location, static_cast<size_t>(end - location));
    output[end - location] = '\0';
  } else if (end - location >= 2 && location[0] == '/' && location[1] == '/') {
    written = snprintf(output, outputSize, "https:%.*s", static_cast<int>(end - location), location);
  } else if (location[0] == '/') {
    WeReadHttpClient::HttpsUrlView parts;
    if (!WeReadHttpClient::parseHttpsUrl(current, parts)) return false;
    written = snprintf(output, outputSize, "https://%.*s%.*s", static_cast<int>(parts.hostLength), parts.host,
                       static_cast<int>(end - location), location);
  } else {
    return false;
  }
  if (written >= 0 && (written == 0 || static_cast<size_t>(written) >= outputSize)) return false;
  WeReadHttpClient::HttpsUrlView verified;
  return WeReadHttpClient::parseHttpsUrl(output, verified);
}

bool validImageRecord(const WeReadStore::ImageRecord& record) {
  if (!memchr(record.href, '\0', sizeof(record.href)) || !memchr(record.url, '\0', sizeof(record.url)) ||
      strncmp(record.href, "images/", 7) != 0 || strstr(record.href, "..") ||
      imageTypeFromHref(record.href) == WeReadProtocol::ImageType::None) {
    return false;
  }
  WeReadHttpClient::HttpsUrlView parts;
  return WeReadHttpClient::parseHttpsUrl(record.url, parts);
}

bool validImageWorkRecord(const WeReadStore::ImageWorkRecord& record) {
  switch (record.state) {
    case WeReadStore::ImageWorkState::Pending:
      return record.attempts < 2 && validImageRecord(record.image);
    case WeReadStore::ImageWorkState::Complete:
    case WeReadStore::ImageWorkState::Skipped:
      return validImageRecord(record.image);
  }
  return false;
}

// Native (batch) chapters keep WeRead's absolute CDN <img src>. Index them so the
// image phase fetches them into images/<file name>, which is where
// Epub::nativeItemPath() resolves absolute srcs.
class NativeImageScanner {
 public:
  NativeImageScanner(const std::string& bookDir, WeReadStore::IndexWriter& writer)
      : bookDir_(bookDir), writer_(writer) {}

  bool feed(const uint8_t* data, const size_t size) {
    for (size_t i = 0; i < size; ++i) {
      if (!feedByte(static_cast<char>(data[i]))) return false;
    }
    return true;
  }
  uint32_t count() const { return count_; }

 private:
  bool feedByte(const char c) {
    if (quote_) {
      if (c == quote_) {
        quote_ = 0;
        return capture_ ? addUrl() : true;
      }
      if (capture_ && valueLen_ + 1 < sizeof(value_)) value_[valueLen_++] = c;
      return true;
    }
    if (inName_) {
      if (isalpha(static_cast<unsigned char>(c)) && nameLen_ + 1 < sizeof(name_)) {
        name_[nameLen_++] = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        return true;
      }
      name_[nameLen_] = '\0';
      inName_ = false;
      inImageTag_ = !strcmp(name_, "img") || !strcmp(name_, "image");
      inTag_ = true;
    }
    if (inTag_) {
      if (c == '>') {
        inTag_ = inImageTag_ = false;
      } else if (c == '"' || c == '\'') {
        quote_ = c;
        capture_ = inImageTag_ && (endsWith("src=") || endsWith("href="));
        valueLen_ = 0;
      } else if (!isspace(static_cast<unsigned char>(c))) {
        memmove(attr_, attr_ + 1, sizeof(attr_) - 1);
        attr_[sizeof(attr_) - 1] = static_cast<char>(tolower(static_cast<unsigned char>(c)));
      }
      return true;
    }
    if (c == '<') {
      inName_ = true;
      nameLen_ = 0;
      memset(attr_, 0, sizeof(attr_));
    }
    return true;
  }

  bool endsWith(const char* suffix) const {
    const size_t n = strlen(suffix);
    return memcmp(attr_ + sizeof(attr_) - n, suffix, n) == 0;
  }

  bool addUrl() {
    std::string url(value_, valueLen_);
    for (size_t at; (at = url.find("&amp;")) != std::string::npos;) url.erase(at + 1, 4);
    if (url.rfind("http://", 0) == 0) url.insert(4, "s");
    if (url.rfind("https://", 0) != 0 || url.size() >= sizeof(WeReadStore::ImageRecord::url)) return true;
    std::string name = url.substr(url.find_last_of('/') + 1);
    name.resize(std::min(name.find_first_of("?#"), name.size()));
    WeReadStore::ImageRecord record;
    const std::string href = "images/" + name;
    if (name.empty() || href.size() >= sizeof(record.href) || href.find("..") != std::string::npos ||
        imageTypeFromHref(href.c_str()) == WeReadProtocol::ImageType::None) {
      return true;
    }
    const std::string local = bookDir_ + "/" + href;
    if (bobo::storage::exists(local.c_str()) || bobo::storage::exists((local + ".bwc").c_str())) return true;
    for (const auto& seen : seen_) {
      if (seen == name) return true;
    }
    seen_.push_back(name);
    memcpy(record.href, href.c_str(), href.size() + 1);
    memcpy(record.url, url.c_str(), url.size() + 1);
    if (!validImageRecord(record)) return true;
    ++count_;
    return writer_.append(&record);
  }

  const std::string& bookDir_;
  WeReadStore::IndexWriter& writer_;
  std::vector<std::string> seen_;
  char name_[8] = {};
  char attr_[6] = {};
  char value_[sizeof(WeReadStore::ImageRecord::url)] = {};
  size_t nameLen_ = 0, valueLen_ = 0;
  char quote_ = 0;
  bool inName_ = false, inTag_ = false, inImageTag_ = false, capture_ = false;
  uint32_t count_ = 0;
};

}  // namespace

bool indexNativeChapterImages(const std::string& bookDir, const uint32_t chapter, uint8_t* buffer,
                              const size_t bufferSize) {
  const std::string indexPath = WeReadStore::imageIndexPath(bookDir, chapter);
  if (bobo::storage::exists(indexPath.c_str())) return true;
  WeReadPrivateCache::Reader input;
  if (!input.open(WeReadStore::readableChapterPath(bookDir, chapter))) return true;  // not downloaded natively
  bobo::storage::ensureDirectoryExists((bookDir + "/chapters").c_str());
  WeReadStore::IndexWriter writer;
  if (!writer.begin(indexPath, WeReadStore::kImageMagic, sizeof(WeReadStore::ImageRecord))) return false;
  NativeImageScanner scanner(bookDir, writer);
  while (input.available()) {
    const int got = input.read(buffer, bufferSize);
    if (got <= 0 || !scanner.feed(buffer, static_cast<size_t>(got))) {
      writer.abort();
      return false;
    }
  }
  if (scanner.count()) LOG_INF("WR", "chapter %u: %u remote images", static_cast<unsigned>(chapter), scanner.count());
  return writer.finish();
}

Operation::Event Operation::finishImagePhase() {
  if (options_.chapterScope == DownloadOptions::ChapterScope::StreamOnly) {
    if (indexFile_.isOpen()) indexFile_.close();
    bookSession_.reset();
    releaseContent();
    phase_ = Phase::Complete;
    return Event::Complete;
  }
  progressStage_ = ProgressStage::Packaging;
  progressCompleted_ = 0;
  progressTotal_ = 0;
  phase_ = Phase::PackageBook;
  return Event::None;
}

Error Operation::prepareImageWork(const WeReadStore::WorkCallback callback, void* const callbackContext) {
  const std::string workPath = WeReadStore::imageWorkPath(bookDir_);
  WeReadStore::IndexWriter writer;
  if (!writer.begin(workPath, WeReadStore::kImageWorkMagic, sizeof(WeReadStore::ImageWorkRecord))) {
    return Error::SdCard;
  }

  progressCompleted_ = 0;
  progressTotal_ = 0;
  workCompleted_ = 0;
  workCached_ = 0;
  workSkipped_ = 0;
  imageRedirects_ = 0;
  imageFilesCreated_ = 0;
  imageBytes_ = 0;
  workStartedAt_ = bobo::time::millis();
  for (uint32_t chapter = firstChapterIndex_; chapter <= lastChapterIndex_; ++chapter) {
    bobo::storage::File images;
    uint32_t imageCount = 0;
    if (!WeReadStore::openImageIndex(WeReadStore::imageIndexPath(bookDir_, chapter), images, imageCount)) {
      continue;
    }
    for (uint32_t image = 0; image < imageCount; ++image) {
      WeReadStore::ImageWorkRecord work;
      if (!WeReadStore::readImageRecord(images, image, work.image) || !validImageRecord(work.image)) {
        writer.abort();
        return Error::Integrity;
      }
      if (validImageFile(bookDir_ + "/" + work.image.href, imageTypeFromHref(work.image.href))) {
        work.state = WeReadStore::ImageWorkState::Complete;
        ++workCached_;
        ++progressCompleted_;
      }
      if (!writer.append(&work)) {
        writer.abort();
        return Error::SdCard;
      }
      ++progressTotal_;
      if (callback) callback(callbackContext);
    }
    if (callback) callback(callbackContext);
  }
  if (!writer.finish()) return Error::SdCard;
  workCount_ = progressTotal_;
  workCursor_ = 0;
  imageHost_[0] = '\0';
  if (indexFile_.isOpen()) indexFile_.close();
  uint32_t verifiedCount = 0;
  if (!WeReadStore::openImageWorkIndexForUpdate(workPath, indexFile_, verifiedCount) || verifiedCount != workCount_) {
    return Error::Integrity;
  }
  bookSession_.reset();
  bookSession_.clearStats();
  progressStage_ = ProgressStage::Images;
  return Error::Ok;
}

Error Operation::requestImage(WeReadStore::ImageRecord& image, WeReadStore::ImageWorkState& state, uint8_t& attempts,
                              uint8_t& redirects, const bool trackProgress, WeReadProtocol::ImageType* detectedType) {
  const WeReadProtocol::ImageType type = imageTypeFromHref(image.href);
  const std::string destination = bookDir_ + "/" + image.href;
  if (detectedType) *detectedType = WeReadProtocol::ImageType::None;
  if (validImageFile(destination, type)) {
    if (detectedType) *detectedType = type;
    state = WeReadStore::ImageWorkState::Complete;
    if (trackProgress) {
      ++workCached_;
      ++progressCompleted_;
    }
    return Error::Ok;
  }
  const std::string partPath = destination + ".part";
  // image.url is only rewritten after the last use of this pointer (on redirect).
  const char* const requestUrl = image.url;
  FileSink file(partPath, kMaxImageBytes, cancelRequested_);

  WeReadHttpClient::Header headers[4] = {
      {"User-Agent", kUserAgent}, {"Accept", WeReadHttpClient::kImageAccept}, {"Referer", kDefaultReferer}};
  size_t headerCount = 3;
  cookie_[0] = '\0';
  if (isWereadUrl(requestUrl)) {
    if (!session_.cookieHeader(cookie_, sizeof(cookie_))) {
      return Error::Protocol;
    }
    headers[headerCount++] = {"Cookie", cookie_};
  }

  WeReadHttpClient::RequestOptions options;
  options.headers = headers;
  options.headerCount = headerCount;
  options.timeoutMs = kRequestTimeoutMs;
  options.readBuffer = ioBuffer_;
  options.readBufferSize = sizeof(ioBuffer_);

  bool hasLocation = false;
  bool locationValid = true;
  // Kept only for the one log line written when the image is given up on.
  char contentType[40] = {};
  url_[0] = '\0';
  responseStatus_ = -1;
  const auto onData = [this, &file](const uint8_t* data, const size_t len) {
    if (responseStatus_ != 200) return true;
    if (!file.file.isOpen() && !resetFile(file)) {
      file.failure = FileSink::Failure::SdCard;
      return false;
    }
    return writeFile(file, data, len);
  };
  const auto onHeader = [this, &hasLocation, &locationValid, &contentType](const char* name, const char* value) {
    if (equalsIgnoreCase(name, "content-type") && value) {
      snprintf(contentType, sizeof(contentType), "%s", value);
      return;
    }
    if (!equalsIgnoreCase(name, "location") || !value) return;
    const size_t length = strlen(value);
    hasLocation = true;
    if (length >= sizeof(url_)) {
      locationValid = false;
      return;
    }
    memcpy(url_, value, length + 1);
  };
  const WeReadHttpClient::Result result =
      WeReadHttpClient::request(bookSession_, requestUrl, options, onData, onHeader, responseStatus_);
  if (file.file.isOpen()) {
    file.file.flush();
    file.file.close();
  }

  WeReadProtocol::ImageType magicType = WeReadProtocol::ImageType::None;
  static constexpr uint8_t kPngMagic[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (file.prefixSize >= sizeof(kPngMagic) && memcmp(file.prefix, kPngMagic, sizeof(kPngMagic)) == 0) {
    magicType = WeReadProtocol::ImageType::Png;
  } else if (file.prefixSize >= 3 && file.prefix[0] == 0xFF && file.prefix[1] == 0xD8 && file.prefix[2] == 0xFF) {
    magicType = WeReadProtocol::ImageType::Jpeg;
  }

  if (file.failure == FileSink::Failure::Cancelled || file.failure == FileSink::Failure::SdCard) {
    removeIfExists(partPath);
    return file.failure == FileSink::Failure::Cancelled ? Error::Cancelled : Error::SdCard;
  }

  if (trackProgress && responseStatus_ == 200) {
    imageBytes_ += file.size;
    if (file.size > 0) ++imageFilesCreated_;
  }

  const auto recoverableFailure = [this, &state, &attempts, &partPath, &file, &contentType, requestUrl, result,
                                   trackProgress](const bool resetSession) {
    if (resetSession) bookSession_.reset();
    removeIfExists(partPath);
    ++attempts;
    if (imageAttemptPending(attempts)) return;
    // One line per abandoned image, from its final attempt: enough to tell a
    // WebP/AVIF answer or an HTML error page from a transport failure.
    char host[64] = {};
    if (!WeReadHttpClient::extractHttpsHost(requestUrl, host, sizeof(host))) host[0] = '\0';
    char head[2 * sizeof(file.prefix) + 1] = {};
    for (size_t i = 0; i < file.prefixSize; ++i) snprintf(head + i * 2, 3, "%02x", file.prefix[i]);
    LOG_INF("WR", "image skipped: host=%s status=%d transport=%u type=%s bytes=%u head=%s", host[0] ? host : "?",
            responseStatus_, static_cast<unsigned>(result), contentType[0] ? contentType : "-",
            static_cast<unsigned>(file.size), head[0] ? head : "-");
    state = WeReadStore::ImageWorkState::Skipped;
    if (trackProgress) {
      ++workSkipped_;
      ++progressCompleted_;
    }
  };

  if (result != WeReadHttpClient::Result::Ok || file.failure == FileSink::Failure::TooLarge) {
    recoverableFailure(true);
    return Error::Ok;
  }

  const bool redirected = responseStatus_ == 301 || responseStatus_ == 302 || responseStatus_ == 303 ||
                          responseStatus_ == 307 || responseStatus_ == 308;
  if (redirected) {
    if (!hasLocation || !locationValid || !imageRedirectAllowed(redirects) ||
        !resolveRedirectUrl(requestUrl, url_, reinterpret_cast<char*>(ioBuffer_), sizeof(url_))) {
      recoverableFailure(false);
      return Error::Ok;
    }
    char destinationHost[128];
    if (!WeReadHttpClient::extractHttpsHost(reinterpret_cast<const char*>(ioBuffer_), destinationHost,
                                            sizeof(destinationHost))) {
      return Error::Protocol;
    }
    LOG_INF("WR", "image redirect: %s -> %s", imageHost_, destinationHost);
    memcpy(image.url, ioBuffer_, strlen(reinterpret_cast<const char*>(ioBuffer_)) + 1);
    attempts = 0;
    ++redirects;
    if (trackProgress) ++imageRedirects_;
    return Error::Ok;
  }

  if (responseStatus_ != 200) {
    recoverableFailure(false);
    return Error::Ok;
  }

  const bool validMagic = detectedType ? magicType != WeReadProtocol::ImageType::None : magicType == type;
  if (!validMagic || file.size == 0) {
    recoverableFailure(false);
    return Error::Ok;
  }

  const std::string finalDestination = detectedType ? bookDir_ + "/" + coverSourceName(magicType) : destination;
  if (!WeReadStore::atomicReplace(partPath, finalDestination)) return Error::SdCard;
  if (detectedType) *detectedType = magicType;
  state = WeReadStore::ImageWorkState::Complete;
  if (trackProgress) {
    ++workCompleted_;
    ++progressCompleted_;
  }
  return Error::Ok;
}

Operation::Event Operation::downloadNextImage() {
  WeReadStore::ImageWorkRecord selected;
  uint32_t selectedIndex = 0;
  bool found = false;
  if (!indexFile_.isOpen()) return fail(Error::Integrity);

  if (!imageHost_[0]) {
    for (uint32_t i = 0; i < workCount_; ++i) {
      WeReadStore::ImageWorkRecord record;
      if (!WeReadStore::readImageWorkRecord(indexFile_, i, record) || !validImageWorkRecord(record)) {
        return fail(Error::Integrity);
      }
      if (record.state != WeReadStore::ImageWorkState::Pending) continue;
      if (!WeReadHttpClient::extractHttpsHost(record.image.url, imageHost_, sizeof(imageHost_))) {
        return fail(Error::Integrity);
      }
      workCursor_ = 0;
      LOG_INF("WR", "image host batch: host=%s", imageHost_);
      break;
    }
  }

  while (imageHost_[0] && workCursor_ < workCount_) {
    const uint32_t current = workCursor_++;
    WeReadStore::ImageWorkRecord record;
    if (!WeReadStore::readImageWorkRecord(indexFile_, current, record) || !validImageWorkRecord(record)) {
      return fail(Error::Integrity);
    }
    if (record.state != WeReadStore::ImageWorkState::Pending) continue;
    char host[128];
    if (!WeReadHttpClient::extractHttpsHost(record.image.url, host, sizeof(host))) return fail(Error::Integrity);
    if (strcmp(host, imageHost_) != 0) continue;
    selected = record;
    selectedIndex = current;
    found = true;
    break;
  }

  if (found) {
    const Error error = requestImage(selected.image, selected.state, selected.attempts, selected.redirects, true);
    if (error == Error::Cancelled) return cancelNow();
    if (error == Error::SdCard) return fail(error);
    if (error != Error::Ok) {
      // One unreachable illustration must not fail the whole book (or the chapter being opened).
      LOG_ERR("WR", "image failed: index=%u error=%u", static_cast<unsigned>(selectedIndex),
              static_cast<unsigned>(error));
      selected.state = WeReadStore::ImageWorkState::Skipped;
      ++workSkipped_;
      bookSession_.reset();
    }
    if (!WeReadStore::updateImageWorkRecord(indexFile_, workCount_, selectedIndex, selected)) {
      return fail(Error::SdCard);
    }
    if (selected.state == WeReadStore::ImageWorkState::Skipped) {
      LOG_INF("WR", "image skipped: index=%u", static_cast<unsigned>(selectedIndex));
    } else if (selected.state == WeReadStore::ImageWorkState::Pending && selected.attempts > 0) {
      LOG_INF("WR", "image retry queued: index=%u retry=%u/1", static_cast<unsigned>(selectedIndex),
              static_cast<unsigned>(selected.attempts));
    }
    logMemory("image processed");
    return Event::None;
  }

  if (!imageHost_[0]) {
    LOG_INF("WR",
            "image phase complete: ms=%lu total=%u downloaded=%u cached=%u skipped=%u bytes=%llu redirects=%u "
            "files=%u tlsNew=%u tlsReused=%u",
            bobo::time::millis() - workStartedAt_, static_cast<unsigned>(progressTotal_), static_cast<unsigned>(workCompleted_),
            static_cast<unsigned>(workCached_), static_cast<unsigned>(workSkipped_),
            static_cast<unsigned long long>(imageBytes_), static_cast<unsigned>(imageRedirects_),
            static_cast<unsigned>(imageFilesCreated_), static_cast<unsigned>(bookSession_.newConnections()),
            static_cast<unsigned>(bookSession_.reusedRequests()));
    bookSession_.reset();
    indexFile_.close();
    return finishImagePhase();
  }

  imageHost_[0] = '\0';
  workCursor_ = 0;
  return Event::None;
}

}  // namespace WeReadClient

#endif
