#include "WeReadCompatibilitySync.h"

#include <ArduinoJson.h>
#include <CryptoPsa.h>
#include <HalMemory.h>
#include <Logging.h>
#include <MD5Builder.h>
#include <Memory.h>
#include <WeReadHttpClient.h>
#include <WeReadNativeProtocol.h>
#include <WeReadProtocol.h>
#include <WeReadReaderState.h>
#include <WeReadStore.h>

#include <algorithm>
#include <ctime>
#include <mutex>

#include "WeReadCommunityData.h"
#include "WeReadReadingTimePolicy.h"
#include <bobo/time.h>
namespace WeReadCompatibilitySync {
namespace {
using Result = WeReadNativeRead::Result;
struct CachedContext {
  char owner[64] = {}, book[64] = {}, ps[128] = {}, pc[128] = {}, token[128] = {}, cookie[1024] = {};
  uint32_t chapter = 0, credential = 0, loadedAt = 0;
  bool valid = false, entered = false;
};
// One recent context amortizes chunked SD backlog uploads. No extra login or
// browser identity; all requests reuse the canonical device session and UA.
CachedContext cached;
std::mutex transport;
struct Work {
  char encodedBook[128] = {}, encodedChapter[128] = {}, sg[65] = {}, appId[64] = {};
  char legacyToken[128] = {};
  uint8_t buffer[8192];  // Also bounds long HTTP response headers.
};
bool md5(const uint8_t* data, size_t size, char out[33]) {
  MD5Builder hash;
  hash.begin();
  hash.add(data, size);
  hash.calculate();
  hash.getChars(out);
  return true;
}
bool sha256(const char* text, char out[65]) {
  uint8_t digest[crypto::SHA256_SIZE];
  const bool ok = crypto::sha256(text, strlen(text), digest);
  if (ok)
    for (size_t i = 0; i < 32; ++i) snprintf(out + i * 2, 3, "%02x", digest[i]);
  return ok;
}
void appId(char* out, size_t size) {
  char prefix[13] = {};
  size_t count = 0;
  const char* cursor = WeReadNativeProtocol::USER_AGENT;
  while (*cursor && count < 12) {
    while (*cursor == ' ') ++cursor;
    const char* first = cursor;
    while (*cursor && *cursor != ' ') ++cursor;
    if (cursor != first) prefix[count++] = char('0' + (cursor - first) % 10);
  }
  uint32_t hash = 0;
  for (const char* p = WeReadNativeProtocol::USER_AGENT; *p; ++p)
    hash = (131 * hash + static_cast<unsigned char>(*p)) & 0x7fffffffU;
  snprintf(out, size, "wb%sh%u", prefix, unsigned(hash));
}
bool stopped(const std::atomic<bool>* cancelled) { return cancelled && cancelled->load(); }
Result context(const char* bookId, const WeReadNativeRead::Position& position, const WeReadStore::Session& session,
               Work& work, const std::string& url, const std::atomic<bool>* cancelled) {
  const uint32_t credential = WeReadProtocol::hashAppId(session.skey, strlen(session.skey));
  if (cached.valid && !strcmp(cached.owner, session.vid) && !strcmp(cached.book, bookId) &&
      cached.chapter == position.chapterUid && cached.credential == credential && bobo::time::millis() - cached.loadedAt < 300000)
    return Result::Ok;
  cached = {};
  if (!session.cookieHeader(cached.cookie, sizeof(cached.cookie))) return Result::Authentication;
  auto state = makeUniqueNoThrow<WeReadProtocol::ReaderStateParser>(bookId);
  if (!state) return Result::NoMemory;
  WeReadHttpClient::Header headers[] = {
      {"User-Agent", WeReadNativeProtocol::USER_AGENT}, {"Cookie", cached.cookie}, {"Accept", "text/html"}};
  WeReadHttpClient::RequestOptions options;
  options.headers = headers;
  options.headerCount = 3;
  options.timeoutMs = 20000;
  options.readBuffer = work.buffer;
  options.readBufferSize = sizeof(work.buffer);
  int status = 0;
  size_t received = 0;
  bool ownerMatches = true;
  bool completeEarly = false;
  const auto result = WeReadHttpClient::request(
      url.c_str(), options,
      [&](const uint8_t* bytes, size_t size) {
        received += size;
        if (stopped(cancelled) || received > 4 * 1024 * 1024 || !state->feed(bytes, size)) return false;
        completeEarly = state->ready();
        return !completeEarly;
      },
      [&](const char* name, const char* value) {
        if (!strcasecmp(name, "date") && value)
          LOG_DBG("RDSYNC", "Server date: %.64s localEpoch=%llu", value,
                  static_cast<unsigned long long>(time(nullptr)));
        if (strcasecmp(name, "set-cookie") || !value) return;
        const char* equal = strchr(value, '=');
        if (!equal) return;
        const size_t keySize = equal - value;
        const char* end = strchr(equal + 1, ';');
        const size_t valueSize = end ? static_cast<size_t>(end - equal - 1) : strlen(equal + 1);
        if (keySize == 6 && !memcmp(value, "wr_vid", 6) &&
            (valueSize != strlen(session.vid) || memcmp(equal + 1, session.vid, valueSize))) {
          ownerMatches = false;
          return;
        }
        if ((keySize == 6 && !memcmp(value, "wr_vid", 6)) || (keySize == 7 && !memcmp(value, "wr_skey", 7)) ||
            (keySize == 5 && (!memcmp(value, "wr_rt", 5) || !memcmp(value, "wr_ql", 5))))
          ownerMatches = ownerMatches && WeReadProtocol::mergeRuntimeCookie(cached.cookie, sizeof(cached.cookie), value,
                                                                            keySize, equal + 1, valueSize);
      },
      status);
  if (stopped(cancelled) ||
      (result != WeReadHttpClient::Result::Ok && !(result == WeReadHttpClient::Result::Aborted && completeEarly)))
    return Result::Network;
  if (!ownerMatches || status == 401 || status == 403) return Result::Authentication;
  if (status != 200 || (!state->complete() && !state->ready())) return Result::InvalidResponse;
  strcpy(cached.ps, state->ps);
  strcpy(cached.pc, state->pc);
  strcpy(cached.token, state->token[0] ? state->token : "3c5c8717f3daf09iop3423zafeqoi");
  snprintf(cached.owner, sizeof(cached.owner), "%s", session.vid);
  snprintf(cached.book, sizeof(cached.book), "%s", bookId);
  String configBody;
  int configStatus = 0;
  WeReadHttpClient::Header configHeaders[] = {{"User-Agent", WeReadNativeProtocol::USER_AGENT},
                                              {"Cookie", cached.cookie},
                                              {"Accept", "application/json"},
                                              {"Referer", url.c_str()},
                                              {"Origin", "https://weread.qq.com"}};
  options.headers = configHeaders;
  options.headerCount = 5;
  const auto configResult = WeReadHttpClient::request(
      "https://weread.qq.com/web/getConfig", options,
      [&](const uint8_t* bytes, size_t size) {
        return !stopped(cancelled) && configBody.length() + size <= 8192 &&
               configBody.concat(reinterpret_cast<const char*>(bytes), size);
      },
      {}, configStatus);
  JsonDocument config;
  if (configResult != WeReadHttpClient::Result::Ok) return Result::Network;
  if (configStatus != 200 || deserializeJson(config, configBody) != DeserializationError::Ok)
    return Result::InvalidResponse;
  const int configError = config["errCode"] | (config["errcode"] | 0);
  const char* configuredToken = config["token"] | "";
  LOG_INF("RDSYNC", "Reader config: HTTP=%d code=%d tokenLen=%u changed=%u", configStatus, configError,
          unsigned(strlen(configuredToken)), unsigned(strcmp(configuredToken, cached.token) != 0));
  if (configError == -2012 || configError == -2013) return Result::Authentication;
  if (configError || !*configuredToken || strlen(configuredToken) >= sizeof(cached.token))
    return Result::InvalidResponse;
  strcpy(cached.token, configuredToken);
  cached.chapter = position.chapterUid;
  cached.credential = credential;
  cached.loadedAt = bobo::time::millis();
  cached.valid = true;
  LOG_INF("RDSYNC", "Scoped compatibility context loaded: bytes=%u psLen=%u tokenLen=%u", unsigned(received),
          unsigned(strlen(cached.ps)), unsigned(strlen(cached.token)));
  return Result::Ok;
}
Outcome transfer(const char* bookId, const WeReadNativeRead::Position& position, uint32_t seconds, const char* owner,
                 bool write, const std::atomic<bool>* cancelled) {
  if (!WeReadReadingTimePolicy::allowsReport(seconds)) return {Result::UnsupportedApi, false};
  if (!WeReadCommunity::validBookId(bookId) || !position.chapterUid || position.percent > 100 || seconds > 300)
    return {};
  std::lock_guard<std::mutex> lock(transport);
  if (stopped(cancelled)) return {Result::Network, false};
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto work = makeUniqueNoThrow<Work>();
  if (!session || !work) return {Result::NoMemory, false};
  if (!WeReadStore::loadSession(*session) || (owner && strcmp(owner, session->vid)))
    return {Result::Authentication, false};
  char chapter[16];
  snprintf(chapter, sizeof(chapter), "%u", unsigned(position.chapterUid));
  if (!WeReadProtocol::encodeId(bookId, md5, work->encodedBook, sizeof(work->encodedBook)) ||
      !WeReadProtocol::encodeId(chapter, md5, work->encodedChapter, sizeof(work->encodedChapter)))
    return {};
  const std::string url =
      std::string("https://weread.qq.com/web/reader/") + work->encodedBook + "k" + work->encodedChapter;
  const auto loaded = context(bookId, position, *session, *work, url, cancelled);
  if (loaded != Result::Ok) return {loaded, false};
  if (!write) return {Result::Ok, false};
  if (!WeReadStore::loadSession(*session) || strcmp(cached.owner, session->vid)) return {Result::Authentication, false};
  const time_t now = time(nullptr);
  if (now < 1704067200 || now > 2145916800) return {};
  const uint64_t timestamp = static_cast<uint64_t>(now) * 1000;
  const uint32_t rn = esp_random() % 1000;
  appId(work->appId, sizeof(work->appId));
  snprintf(reinterpret_cast<char*>(work->buffer), sizeof(work->buffer), "%llu%u%s",
           static_cast<unsigned long long>(timestamp), unsigned(rn), cached.token);
  if (!sha256(reinterpret_cast<const char*>(work->buffer), work->sg)) return {};
  if (!WeReadProtocol::hasUsablePclts(cached.pc)) {
    char text[16];
    snprintf(text, sizeof(text), "%u", unsigned(now));
    if (!WeReadProtocol::encodeId(text, md5, cached.pc, sizeof(cached.pc))) return {};
  }
  JsonDocument payload;
  payload["appId"] = work->appId;
  payload["b"] = work->encodedBook;
  payload["c"] = work->encodedChapter;
  payload["ci"] = position.chapterIndex;
  payload["co"] = position.chapterOffset;
  payload["pr"] = position.percent;
  payload["ct"] = static_cast<uint32_t>(now);
  payload["pc"] = cached.pc;
  payload["ps"] = cached.ps;
  payload["rn"] = rn;
  payload["rt"] = seconds;
  payload["sg"] = work->sg;
  payload["sm"] = "";
  payload["ts"] = timestamp;
  auto send = [&](bool enter) -> Outcome {
    if (stopped(cancelled)) return {Result::Network, false};
    JsonDocument message;
    message.set(payload.as<JsonVariantConst>());
    if (enter) {
      message.remove("rn");
      message.remove("rt");
      message.remove("sg");
      message.remove("ts");
    }
    static constexpr const char* keys[] = {"appId", "b",  "c",  "ci", "co", "ct", "pc",
                                           "pr",    "ps", "rn", "rt", "sg", "sm", "ts"};
    String query;
    if (!query.reserve(2048)) return {Result::NoMemory, false};
    for (const char* key : keys) {
      if (message[key].isNull()) continue;
      const String value = message[key].as<String>();
      if (!WeReadProtocol::urlEncode(value.c_str(), reinterpret_cast<char*>(work->buffer), sizeof(work->buffer)))
        return {};
      if (query.length()) query += '&';
      query += key;
      query += '=';
      query += reinterpret_cast<char*>(work->buffer);
      if (query.length() > 2048) return {};
    }
    char signature[24];
    if (!WeReadProtocol::signQuery(query.c_str(), signature, sizeof(signature))) return {};
    message["s"] = signature;
    String body;
    if (!body.reserve(2048)) return {Result::NoMemory, false};
    serializeJson(message, body);
    WeReadHttpClient::Header headers[] = {{"User-Agent", WeReadNativeProtocol::USER_AGENT},
                                          {"Cookie", cached.cookie},
                                          {"Accept", "application/json"},
                                          {"Content-Type", "application/json"},
                                          {"Referer", url.c_str()},
                                          {"Origin", "https://weread.qq.com"}};
    WeReadHttpClient::RequestOptions options;
    options.headers = headers;
    options.headerCount = 6;
    options.method = "POST";
    options.timeoutMs = 8000;
    options.body = reinterpret_cast<const uint8_t*>(body.c_str());
    options.bodySize = body.length();
    options.readBuffer = work->buffer;
    options.readBufferSize = sizeof(work->buffer);
    String response;
    int status = 0;
    if (!WeReadReadingTimePolicy::allowsReport(seconds)) return {Result::UnsupportedApi, false};
    const auto sent = WeReadHttpClient::request(
        "https://weread.qq.com/web/book/read", options,
        [&](const uint8_t* bytes, size_t size) {
          return response.length() + size <= 4096 && response.concat(reinterpret_cast<const char*>(bytes), size);
        },
        {}, status);
    if (sent != WeReadHttpClient::Result::Ok || status >= 500) return {Result::Network, !enter};
    if (status == 401 || status == 403) return {Result::Authentication, false};
    JsonDocument reply;
    if (deserializeJson(reply, response) != DeserializationError::Ok) return {Result::InvalidResponse, !enter};
    for (JsonPairConst field : reply.as<JsonObjectConst>())
      if (field.value().is<uint32_t>())
        LOG_DBG("RDSYNC", "Receipt %s=%u", field.key().c_str(), unsigned(field.value().as<uint32_t>()));
    const int code = reply["errcode"] | (reply["errCode"] | 0);
    if (code == -2012 || code == -2013) return {Result::Authentication, false};
    const bool accepted = status == 200 && code == 0 && ((reply["succ"] | 0) == 1 || !reply["synckey"].isNull());
    LOG_INF("RDSYNC", "Compatibility report: enter=%u seconds=%u HTTP=%d code=%d accepted=%u", unsigned(enter),
            unsigned(enter ? 0 : seconds), status, code, unsigned(accepted));
    return {accepted ? Result::Ok : Result::Rejected, accepted && !enter};
  };
  if (!cached.entered) {
    const auto entry = send(true);
    if (entry.result != Result::Ok) {
      cached.valid = false;
      return entry;
    }
    cached.entered = true;
  }
  const auto result = send(false);
  if (result.result != Result::Ok) cached.valid = false;
  return result;
}
}  // namespace
Outcome report(const char* bookId, const WeReadNativeRead::Position& position, uint32_t seconds, const char* owner,
               const std::atomic<bool>* cancelled) {
  if (!WeReadReadingTimePolicy::allowsReport(seconds)) return {Result::UnsupportedApi, false};
  return transfer(bookId, position, seconds, owner, true, cancelled);
}
Result addToShelf(const char* bookId, const char* owner, const std::atomic<bool>* cancelled) {
  if (!WeReadCommunity::validBookId(bookId) || stopped(cancelled)) return Result::Rejected;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto work = makeUniqueNoThrow<Work>();
  auto cookie = makeUniqueNoThrow<char[]>(1024);
  if (!session || !work || !cookie) return Result::NoMemory;
  if (!WeReadStore::loadSession(*session) || strcmp(session->vid, owner) || !session->cookieHeader(cookie.get(), 1024))
    return Result::Authentication;
  char body[180];
  const int size = snprintf(body, sizeof(body), "{\"bookIds\":[\"%s\"]}", bookId);
  WeReadHttpClient::Header headers[] = {{"User-Agent", WeReadNativeProtocol::USER_AGENT},
                                        {"Cookie", cookie.get()},
                                        {"Content-Type", "application/json"},
                                        {"Origin", "https://weread.qq.com"},
                                        {"Referer", "https://weread.qq.com/"}};
  WeReadHttpClient::RequestOptions options;
  options.method = "POST";
  options.body = reinterpret_cast<const uint8_t*>(body);
  options.bodySize = size;
  options.headers = headers;
  options.headerCount = 5;
  options.timeoutMs = 8000;
  options.readBuffer = work->buffer;
  options.readBufferSize = sizeof(work->buffer);
  String response;
  int status = 0;
  const auto received = WeReadHttpClient::request(
      "https://weread.qq.com/web/shelf/add", options,
      [&](const uint8_t* data, size_t bytes) {
        return !stopped(cancelled) && response.length() + bytes <= 8192 &&
               response.concat(reinterpret_cast<const char*>(data), bytes);
      },
      {}, status);
  JsonDocument doc;
  if (received != WeReadHttpClient::Result::Ok) return Result::Network;
  if (status == 401 || status == 403) return Result::Authentication;
  if (status != 200 || deserializeJson(doc, response) != DeserializationError::Ok) return Result::Rejected;
  LOG_INF("WR", "Shelf compatibility response: HTTP=%d success=%d code=%d", status, doc["succ"] | 0,
          doc["errCode"] | (doc["errcode"] | 0));
  return (doc["succ"] | 0) == 1 ? Result::Ok : Result::Rejected;
}
namespace {
// One read of the web reader's record with the stored session's cookies.
Result readProgressOnce(const char* bookId, WeReadNativeRead::Remote& out, const char* owner,
                        const std::atomic<bool>* cancelled) {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto cookie = makeUniqueNoThrow<char[]>(1024);
  auto buffer = HalMemory::allocatePsram(8192);  // also bounds long response headers
  if (!session || !cookie || !buffer) return Result::NoMemory;
  if (!WeReadStore::loadSession(*session) || (owner && *owner && strcmp(owner, session->vid)) ||
      !session->cookieHeader(cookie.get(), 1024))
    return Result::Authentication;
  const std::string url =
      std::string("https://weread.qq.com/web/book/getProgress?bookId=") + bookId + "&_=" + std::to_string(bobo::time::millis());
  WeReadHttpClient::Header headers[] = {{"User-Agent", WeReadNativeProtocol::USER_AGENT},
                                        {"Cookie", cookie.get()},
                                        {"Accept", "application/json"},
                                        {"Referer", "https://weread.qq.com/"}};
  WeReadHttpClient::RequestOptions options;
  options.headers = headers;
  options.headerCount = 4;
  options.timeoutMs = 8000;
  options.readBuffer = buffer.get();
  options.readBufferSize = 8192;
  String response;
  int status = 0;
  const auto received = WeReadHttpClient::request(
      url.c_str(), options,
      [&](const uint8_t* bytes, size_t size) {
        return !stopped(cancelled) && response.length() + size <= 8192 &&
               response.concat(reinterpret_cast<const char*>(bytes), size);
      },
      {}, status);
  LOG_DBG("RDSYNC", "Web /book/getProgress: HTTP %d, %u bytes", status, static_cast<unsigned>(response.length()));
  if (stopped(cancelled) || received != WeReadHttpClient::Result::Ok || status >= 500) return Result::Network;
  if (status == 401 || status == 403) return Result::Authentication;
  JsonDocument doc;
  if (status != 200 || deserializeJson(doc, response) != DeserializationError::Ok) return Result::InvalidResponse;
  const int code = doc["errcode"] | (doc["errCode"] | 0);
  if (code == -2012 || code == -2013) {
    LOG_DBG("RDSYNC", "Web /book/getProgress: session expired (%d)", code);
    return Result::Authentication;
  }
  if (code) return Result::InvalidResponse;
  const JsonVariantConst book = doc["book"];
  out = {};
  out.position = {book["chapterUid"] | 0U, book["chapterIdx"] | 0U, book["chapterOffset"] | 0U,
                  std::min<uint32_t>(100, book["progress"] | 0U)};
  out.readingSeconds = book["readingTime"] | 0U;
  out.updatedAt = book["updateTime"] | 0U;
  return Result::Ok;
}
}  // namespace
Result readProgress(const char* bookId, WeReadNativeRead::Remote& out, const char* owner,
                    const std::atomic<bool>* cancelled) {
  if (!WeReadCommunity::validBookId(bookId)) return Result::Rejected;
  const auto result = readProgressOnce(bookId, out, owner, cancelled);
  if (result != Result::Authentication || stopped(cancelled)) return result;
  // An expired wr_skey (-2012, e.g. at boot): renew the stored session the way the
  // shelf path does (the native API's 401 -> device-login renewal; the new token is
  // the web cookie as well), then read once more.
  const auto renewed = WeReadNativeRead::renewStoredSession();
  LOG_INF("RDSYNC", "Session renewed for the per-book read: result=%u", unsigned(renewed));
  return renewed == Result::Ok ? readProgressOnce(bookId, out, owner, cancelled) : result;
}
bool inspectProgress(const char* bookId) {
  if (!WeReadCommunity::validBookId(bookId)) return false;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto work = makeUniqueNoThrow<Work>();
  if (!session || !work || !WeReadStore::loadSession(*session)) return false;
  auto cookie = makeUniqueNoThrow<char[]>(1024);
  if (!cookie || !session->cookieHeader(cookie.get(), 1024)) return false;
  const std::string url =
      std::string("https://weread.qq.com/web/book/getProgress?bookId=") + bookId + "&_=" + std::to_string(bobo::time::millis());
  WeReadHttpClient::Header headers[] = {{"User-Agent", WeReadNativeProtocol::USER_AGENT},
                                        {"Cookie", cookie.get()},
                                        {"Accept", "application/json"},
                                        {"Referer", "https://weread.qq.com/"}};
  WeReadHttpClient::RequestOptions options;
  options.headers = headers;
  options.headerCount = 4;
  options.timeoutMs = 8000;
  options.readBuffer = work->buffer;
  options.readBufferSize = sizeof(work->buffer);
  String response;
  int status = 0;
  const auto received = WeReadHttpClient::request(
      url.c_str(), options,
      [&](const uint8_t* bytes, size_t size) {
        return response.length() + size <= 16384 && response.concat(reinterpret_cast<const char*>(bytes), size);
      },
      {}, status);
  JsonDocument doc;
  if (received != WeReadHttpClient::Result::Ok || status != 200 ||
      deserializeJson(doc, response) != DeserializationError::Ok) {
    LOG_INF("RDSYNC", "Readback HTTP=%d transport=%u", status, unsigned(received));
    return false;
  }
  for (JsonPairConst field : doc.as<JsonObjectConst>())
    if (field.value().is<uint32_t>())
      LOG_INF("RDSYNC", "Readback root.%s=%u", field.key().c_str(), unsigned(field.value().as<uint32_t>()));
  for (JsonPairConst field : doc["book"].as<JsonObjectConst>())
    if (field.value().is<uint32_t>())
      LOG_INF("RDSYNC", "Readback book.%s=%u", field.key().c_str(), unsigned(field.value().as<uint32_t>()));
  return true;
}
bool inspectCurrentSession(const char* bookId, bool checkWrite) {
  WeReadNativeRead::Remote remote;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  if (!session || !WeReadStore::loadSession(*session) ||
      WeReadNativeRead::fetch(bookId, remote, session->vid) != Result::Ok)
    return false;
  return transfer(bookId, remote.position, 0, session->vid, checkWrite, nullptr).result == Result::Ok;
}
}  // namespace WeReadCompatibilitySync
