#include "WeReadClient.h"
#include <bobo/os.h>
#include <bobo/sys.h>
#ifdef ENABLE_CHINESE_VERSION

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <Logging.h>
#include <SdPaths.h>
#include <strings.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

#include "WeReadClientInternal.h"

namespace WeReadClient {
namespace {

constexpr const char* kOrigin = "https://weread.qq.com";
constexpr const char* kChannel = WeReadNativeProtocol::CHANNEL;

bool mergeSessionCookies(const WeReadStore::Session& session, char* cookie, const size_t cookieSize) {
  if (session.vid[0] &&
      !WeReadProtocol::mergeRuntimeCookie(cookie, cookieSize, "wr_vid", 6, session.vid, strlen(session.vid))) {
    return false;
  }
  if (session.skey[0] &&
      !WeReadProtocol::mergeRuntimeCookie(cookie, cookieSize, "wr_skey", 7, session.skey, strlen(session.skey))) {
    return false;
  }
  return !session.rt[0] ||
         WeReadProtocol::mergeRuntimeCookie(cookie, cookieSize, "wr_rt", 5, session.rt, strlen(session.rt));
}

}  // namespace

std::atomic<Operation*> contentOwner{nullptr};

void logMemory([[maybe_unused]] const char* phase) {
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 2
#if defined(SIMULATOR) || defined(CROSSPOINT_EMULATED)
  constexpr int core = -1;
#else
  const int core = xPortGetCoreID();
#endif
#if defined(BOARD_HAS_PSRAM)
  const unsigned freePsram = bobo::sys::free_psram();
  const unsigned largestPsram = bobo::sys::max_alloc_psram();
#else
  constexpr unsigned freePsram = 0;
  constexpr unsigned largestPsram = 0;
#endif
  LOG_DBG("WR", "%s: core=%d internal=%u largest=%u psram=%u psramLargest=%u stackFree=%u", phase, core,
          static_cast<unsigned>(bobo::sys::free_heap()), static_cast<unsigned>(bobo::sys::max_alloc_heap()), freePsram,
          largestPsram, static_cast<unsigned>(bobo::os::stack_low_water(nullptr)));
#endif
}

void logJobComplete() {
  LOG_INF("WR", "job complete");
  logMemory("job complete");
}

bool noOpFinish(void*) { return true; }

bool equalsIgnoreCase(const char* left, const char* right) {
  if (!left || !right) return false;
  while (*left && *right) {
    if (std::tolower(static_cast<unsigned char>(*left)) != std::tolower(static_cast<unsigned char>(*right))) {
      return false;
    }
    ++left;
    ++right;
  }
  return *left == '\0' && *right == '\0';
}

const char* imageTypeName(const WeReadProtocol::ImageType type) {
  switch (type) {
    case WeReadProtocol::ImageType::None:
      return "none";
    case WeReadProtocol::ImageType::Detect:
      return "detect";
    case WeReadProtocol::ImageType::Jpeg:
      return "jpeg";
    case WeReadProtocol::ImageType::Png:
      return "png";
  }
  return "invalid";
}

bool absorbSetCookie(const char* headerName, const char* headerValue, char* cookie, const size_t cookieSize) {
  if (!equalsIgnoreCase(headerName, "set-cookie") || !headerValue) return true;
  while (std::isspace(static_cast<unsigned char>(*headerValue))) ++headerValue;
  const char* equals = strchr(headerValue, '=');
  if (!equals) return true;
  const char* nameEnd = equals;
  while (nameEnd > headerValue && std::isspace(static_cast<unsigned char>(nameEnd[-1]))) --nameEnd;
  const size_t nameLen = static_cast<size_t>(nameEnd - headerValue);
  if (nameLen < 3 || memcmp(headerValue, "wr_", 3) != 0) return true;

  const char* value = equals + 1;
  while (std::isspace(static_cast<unsigned char>(*value))) ++value;
  const char* end = strchr(equals + 1, ';');
  if (!end) end = headerValue + strlen(headerValue);
  while (end > value && std::isspace(static_cast<unsigned char>(end[-1]))) --end;
  const size_t valueLen = static_cast<size_t>(end - value);
  if (!WeReadProtocol::mergeRuntimeCookie(cookie, cookieSize, headerValue, nameLen, value, valueLen)) {
    LOG_ERR("WR", "runtime cookie rejected");
    return false;
  }

  // Device tokens come only from the native login/renewal JSON response.
  // Set-Cookie belongs to the transient cookie jar, never the native session.
  LOG_DBG("WR", "runtime cookie accepted: name=%.*s", static_cast<int>(nameLen), headerValue);
  return true;
}

bool Operation::prepareApiHeaders(WeReadHttpClient::Header (&headers)[kMaxApiHeaders], size_t& headerCount,
                                  const char* accept, const bool jsonBody) {
  headerCount = 0;
  headers[headerCount++] = {"User-Agent", kUserAgent};
  headers[headerCount++] = {"Accept", accept};
  headers[headerCount++] = {"CLIENT_TYPE", "1"};
  headers[headerCount++] = {"X-Is-Serverside", "1"};
  headers[headerCount++] = {"channel", kChannel};
  headers[headerCount++] = {"Origin", kOrigin};
  headers[headerCount++] = {"Referer", kDefaultReferer};
  if (jsonBody) headers[headerCount++] = {"Content-Type", "application/json;charset=UTF-8"};
  if (!mergeSessionCookies(session_, cookie_, sizeof(cookie_))) return false;
  if (session_.valid()) {
    headers[headerCount++] = {"vid", session_.vid};
    headers[headerCount++] = {"accessToken", session_.skey};
  }
  if (cookie_[0]) headers[headerCount++] = {"Cookie", cookie_};
  return true;
}

Error Operation::apiRequest(const char* method, const char* path, const uint8_t* body, const size_t bodySize,
                            ResponseSink& sink, WeReadHttpClient::Session* reusableSession) {
  if (!WeReadNativeProtocol::allowedPath(path)) {
    LOG_ERR("WR", "Unsupported non-native API route");
    return Error::Unavailable;
  }
  WeReadHttpClient::Header headers[kMaxApiHeaders] = {};
  size_t headerCount = 0;
  if (!prepareApiHeaders(headers, headerCount, "application/json, text/plain, */*", bodySize > 0)) {
    return Error::Protocol;
  }

  WeReadHttpClient::RequestOptions options;
  options.method = method;
  options.body = body;
  options.bodySize = bodySize;
  options.headers = headers;
  options.headerCount = headerCount;
  options.timeoutMs = kRequestTimeoutMs;
  options.readBuffer = ioBuffer_;
  options.readBufferSize = sizeof(ioBuffer_);

  if (!sink.reset(sink.ctx)) return Error::SdCard;
  const int urlLength = snprintf(url_, sizeof(url_), "%s%s", kApiHost, path);
  if (urlLength <= 0 || static_cast<size_t>(urlLength) >= sizeof(url_)) return Error::Protocol;
  const auto onData = [&sink](const uint8_t* data, const size_t len) { return sink.write(sink.ctx, data, len); };
  bool cookiesOk = true;
  const auto onHeader = [this, &cookiesOk](const char* name, const char* value) {
    if (name && strcasecmp(name, "Date") == 0) WeReadStore::noteServerDate(value);
    cookiesOk = absorbSetCookie(name, value, cookie_, sizeof(cookie_)) && cookiesOk;
  };
  const auto result =
      reusableSession ? WeReadHttpClient::request(*reusableSession, url_, options, onData, onHeader, responseStatus_)
                      : WeReadHttpClient::request(url_, options, onData, onHeader, responseStatus_);
  if (result == WeReadHttpClient::Result::Ok) {
    if (!sink.finish(sink.ctx)) return sink.writeError;
    return cookiesOk ? Error::Ok : Error::Protocol;
  }
  if (result == WeReadHttpClient::Result::Aborted) return sink.writeError;
  return Error::Network;
}

WeReadProtocol::ImageType imageTypeFromHref(const char* href) {
  if (!href) return WeReadProtocol::ImageType::None;
  const size_t length = strlen(href);
  if (length > 4 && strcasecmp(href + length - 4, ".jpg") == 0) return WeReadProtocol::ImageType::Jpeg;
  if (length > 4 && strcasecmp(href + length - 4, ".png") == 0) return WeReadProtocol::ImageType::Png;
  return WeReadProtocol::ImageType::None;
}

bool validImageFile(const std::string& path, const WeReadProtocol::ImageType type) {
  bobo::storage::File file;
  uint8_t prefix[8] = {};
  if ((type != WeReadProtocol::ImageType::Jpeg && type != WeReadProtocol::ImageType::Png) ||
      !bobo::storage::openFileForRead("WR", path, file) || file.fileSize64() == 0 || file.fileSize64() > kMaxImageBytes) {
    return false;
  }
  const size_t wanted = type == WeReadProtocol::ImageType::Png ? sizeof(prefix) : 3;
  if (file.read(prefix, wanted) != static_cast<int>(wanted)) return false;
  static constexpr uint8_t kPng[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  return type == WeReadProtocol::ImageType::Png ? memcmp(prefix, kPng, sizeof(kPng)) == 0
                                                : prefix[0] == 0xFF && prefix[1] == 0xD8 && prefix[2] == 0xFF;
}

const char* coverSourceName(const WeReadProtocol::ImageType type) {
  return type == WeReadProtocol::ImageType::Png ? "cover.source.png" : "cover.source.jpg";
}

WeReadProtocol::ImageType findCoverSource(const std::string& bookDir, std::string& path) {
  // Cold path: reuse one bounded (< 100-byte) path string while cover bytes stay on SD.
  path.reserve(bookDir.size() + sizeof("/cover.source.png"));
  path = bookDir;
  path += "/cover.source.png";
  if (validImageFile(path, WeReadProtocol::ImageType::Png)) return WeReadProtocol::ImageType::Png;
  path.resize(bookDir.size());
  path += "/cover.source.jpg";
  if (validImageFile(path, WeReadProtocol::ImageType::Jpeg)) return WeReadProtocol::ImageType::Jpeg;
  path.clear();
  return WeReadProtocol::ImageType::None;
}

void removeIfExists(const std::string& path) {
  if (bobo::storage::exists(path.c_str())) bobo::storage::remove(path.c_str());
}

std::string epubCachePath(const std::string& bookPath) { return sdpaths::epubCacheDir(bookPath); }

void cleanupTransient(const std::string& bookDir, const std::string& finalPartPath) {
  // Shard/encoded/decoded names are from the retired per-chapter pipeline; an
  // interrupted job on older firmware may still have left them behind.
  static constexpr const char* kNames[] = {"/shard0.part",  "/shard1.part",     "/shard3.part", "/encoded.part",
                                           "/decoded.part", "/central.part",    "/nav.part",    "/content.part",
                                           "/images.work",  "/images.work.part"};
  std::string path = bookDir;
  for (const char* name : kNames) {
    path.resize(bookDir.size());
    path += name;
    removeIfExists(path);
  }
  if (!finalPartPath.empty()) removeIfExists(finalPartPath);
}

void cleanupDetailTransient(const std::string& bookDir) {
  static constexpr const char* kNames[] = {"/detail.bin.part", "/cover.source.jpg.part", "/cover.source.png.part"};
  std::string path = bookDir;
  for (const char* name : kNames) {
    path.resize(bookDir.size());
    path += name;
    removeIfExists(path);
  }
  removeIfExists(WeReadStore::coverPath(bookDir) + ".part");
}

}  // namespace WeReadClient

#endif
