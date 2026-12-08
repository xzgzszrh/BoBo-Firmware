#include "WeReadNativeRead.h"
#include "apps/WeReadInstall.h"
#include <bobo/time.h>
#include <ArduinoJson.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <WeReadHttpClient.h>
#include <WeReadNativeProtocol.h>
#include <WeReadProtocol.h>
#include <WeReadStore.h>
#include <strings.h>

#include <algorithm>
#include <atomic>

#include "WeReadCommunityData.h"
#include "WeReadCompatibilitySync.h"
#include "WeReadReadingSync.h"
#include "WeReadReadingTimePolicy.h"
#include <bobo/sys.h>
namespace WeReadNativeRead {
namespace {
Result request(const char* path, const char* body, JsonDocument& response,
               const WeReadStore::Session* explicitSession = nullptr,
               WeReadProtocol::RemoteProgressParser* progress = nullptr, bool statusOnly = false,
               uint32_t reportSeconds = 0) {
  if (!weread::installed() || !WeReadNativeProtocol::allowedPath(path)) return Result::Rejected;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  auto cookie = makeUniqueNoThrow<char[]>(1024);
  auto buffer = makeUniqueNoThrow<uint8_t[]>(1024);
  if (!session || !cookie || !buffer) return Result::NoMemory;
  if (explicitSession)
    *session = *explicitSession;
  else {
    if (!WeReadStore::loadSession(*session)) return Result::Authentication;
  }
  if (!session->cookieHeader(cookie.get(), 1024)) return Result::Authentication;
  LOG_DBG("RDSYNC", "Native authentication lengths: vid=%u token=%u", unsigned(strlen(session->vid)),
          unsigned(strlen(session->skey)));
  WeReadHttpClient::Header headers[8] = {{"User-Agent", WeReadNativeProtocol::USER_AGENT},
                                         {"Accept", "application/json, text/plain, */*"},
                                         {"Content-Type", "application/json"}};
  size_t headerCount = 3;
  if (strncmp(path, "/weblogin", 9) != 0) {
    headers[headerCount++] = {"vid", session->vid};
    headers[headerCount++] = {"accessToken", session->skey};
    headers[headerCount++] = {"Cookie", cookie.get()};
  }
  WeReadHttpClient::RequestOptions options;
  options.method = body ? "POST" : "GET";
  options.body = reinterpret_cast<const uint8_t*>(body);
  options.bodySize = body ? strlen(body) : 0;
  options.headers = headers;
  options.headerCount = headerCount;
  options.timeoutMs = 8000;
  options.readBuffer = buffer.get();
  options.readBufferSize = 1024;
  String received;
  bool overflow = false;
  size_t total = 0;
  const std::string url = std::string(WeReadNativeProtocol::HOST) + path;
  int status = 0;
  if (!WeReadReadingTimePolicy::allowsReport(reportSeconds)) return Result::UnsupportedApi;
  const auto result = WeReadHttpClient::request(
      url.c_str(), options,
      [&](const uint8_t* bytes, size_t count) {
        total += count;
        if (progress) return progress->feed(bytes, count);
        if (received.length() + count > 24 * 1024) {
          overflow = true;
          return false;
        }
        return received.concat(reinterpret_cast<const char*>(bytes), count);
      },
      [](const char* name, const char* value) {
        if (name && strcasecmp(name, "Date") == 0) WeReadStore::noteServerDate(value);
      },
      status);
  // The path only up to its query: /weblogin carries the tokens there.
  const char* query = strchr(path, '?');
  LOG_DBG("RDSYNC", "Native %.*s: HTTP %d, %u bytes", static_cast<int>(query ? query - path : strlen(path)), path,
          status, static_cast<unsigned>(total));
  if (status == 401 || status == 403) {
    JsonDocument error;
    if (!progress && deserializeJson(error, received) == DeserializationError::Ok)
      LOG_ERR("RDSYNC", "Native rejection: status=%d code=%d message=%.160s", status,
              error["errcode"] | (error["errCode"] | 0), error["errmsg"] | (error["message"] | ""));
    return Result::Authentication;
  }
  // A session check only needs the status: an expired token is a 401/403 or a
  // tiny errcode body, so a 200 that outgrows the buffer (a shelf of several
  // hundred books) is a valid session, not a network failure.
  if (statusOnly && overflow && status == 200) return Result::Ok;
  if (result != WeReadHttpClient::Result::Ok) return Result::Network;
  if (status != 200) {
    LOG_ERR("RDSYNC", "Native read HTTP status=%d", status);
    return Result::Rejected;
  }
  if (progress) {
    if (progress->errorCode() != 0) return progress->errorCode() == -2012 ? Result::Authentication : Result::Rejected;
    return progress->completeDocument() && progress->bookSeen() ? Result::Ok : Result::InvalidResponse;
  }
  if (deserializeJson(response, received) != DeserializationError::Ok) return Result::InvalidResponse;
  const int code = !response["errcode"].isNull() ? response["errcode"].as<int>() : response["errCode"].as<int>();
  if (code == -2012 || code == -2013) return Result::Authentication;
  if (code != 0) {
    LOG_ERR("RDSYNC", "Native read rejected, code=%d", code);
    return Result::Rejected;
  }
  return Result::Ok;
}
std::string deviceLoginPath(JsonObjectConst params) {
  auto encoded = makeUniqueNoThrow<char[]>(1536);
  if (!encoded) return {};
  std::string result = "/weblogin?platform=desktop";
  result.reserve(1536);
  for (JsonPairConst pair : params) {
    const String value = pair.value().as<String>();
    if (!WeReadProtocol::urlEncode(value.c_str(), encoded.get(), 1536)) return {};
    result += '&';
    result += pair.key().c_str();
    result += '=';
    result += encoded.get();
  }
  return result;
}
void saveProfile(JsonVariantConst root, const char* owner) {
  const char* name = root["wxNickName"] | (root["userName"] | (root["name"] | ""));
  const char* avatar = root["wxHeadImg"] | (root["avatarUrl"] | (root["avatar"] | ""));
  if (!*name) return;
  JsonDocument doc;
  doc["owner"] = owner;
  doc["nickname"] = WeReadCommunity::boundedText(name, 192);
  doc["avatar"] = WeReadCommunity::boundedText(avatar, 1024);
  String text;
  serializeJson(doc, text);
  const char* part = BOBO_SD_WEREAD_DIR "/profile.json.part";
  if (bobo::storage::writeFile(part, text)) bobo::storage::replaceFile(part, BOBO_SD_WEREAD_DIR "/profile.json");
}
Result authenticatedRequest(const char* path, const char* body, JsonDocument& response,
                            const char* expectedOwner = nullptr,
                            WeReadProtocol::RemoteProgressParser* progress = nullptr, bool statusOnly = false,
                            uint32_t reportSeconds = 0) {
  auto bound = makeUniqueNoThrow<WeReadStore::Session>();
  if (!bound) return Result::NoMemory;
  if (!WeReadStore::loadSession(*bound) || (expectedOwner && strcmp(bound->vid, expectedOwner)))
    return Result::Authentication;
  if (progress) progress->reset();
  Result result = request(path, body, response, bound.get(), progress, statusOnly, reportSeconds);
  if (result != Result::Authentication) return result;
  auto native = makeUniqueNoThrow<WeReadStore::Session>();
  auto web = makeUniqueNoThrow<WeReadStore::Session>();
  if (!native || !web) return Result::NoMemory;
  if (!WeReadStore::loadSession(*native) || !WeReadStore::loadSession(*web) || strcmp(native->vid, web->vid) ||
      strcmp(native->vid, bound->vid) || !native->rt[0] || !strcmp(native->rt, "None") || !strcmp(native->rt, "null"))
    return result;
  JsonDocument renewal;
  renewal["vid"] = native->vid;
  renewal["refreshToken"] = native->rt;
  char device[32];
  snprintf(device, sizeof(device), "crosspoint-%012llx", static_cast<unsigned long long>(bobo::sys::efuse_mac()));
  renewal["deviceId"] = device;
  renewal["deviceType"] = 7;
  renewal["deviceName"] = WeReadNativeProtocol::DEVICE_NAME;
  renewal["isFromweb"] = 0;
  String payload;
  serializeJson(renewal, payload);
  JsonDocument fresh;
  const auto renewalPath = deviceLoginPath(renewal.as<JsonObjectConst>());
  if (renewalPath.empty()) return Result::NoMemory;
  result = request(renewalPath.c_str(), payload.c_str(), fresh, native.get());
  if (result != Result::Ok) return result;
  const char* token = fresh["accessToken"] | "";
  const char* refresh = fresh["refreshToken"] | native->rt;
  if (!*token || strlen(token) >= sizeof(native->skey) || strlen(refresh) >= sizeof(native->rt))
    return Result::InvalidResponse;
  strcpy(native->skey, token);
  if (refresh != native->rt) strcpy(native->rt, refresh);
  if (!WeReadStore::saveSession(*native)) return Result::Rejected;
  saveProfile(fresh.as<JsonVariantConst>(), native->vid);
  response.clear();
  if (progress) progress->reset();
  const auto retried = request(path, body, response, native.get(), progress, statusOnly, reportSeconds);
  return retried == Result::Authentication && !strcmp(path, "/book/read") ? Result::UnsupportedApi : retried;
}

}  // namespace
bool cachedProfile(std::string& nickname, std::string& avatar) {
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  if (!session || !WeReadStore::loadSession(*session)) return false;
  std::string text;
  if (!bobo::storage::readFileToString("RDSYNC", BOBO_SD_WEREAD_DIR "/profile.json", 2048, text)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, text) != DeserializationError::Ok || strcmp(doc["owner"] | "", session->vid)) return false;
  nickname = doc["nickname"] | "";
  avatar = doc["avatar"] | "";
  return !nickname.empty();
}
Result renewStoredSession() {
  if (!weread::installed()) return Result::Rejected;
  JsonDocument response;
  return authenticatedRequest("/shelf/sync?onlyBookid=1", nullptr, response, nullptr, nullptr, true);
}
Result completeWebLogin(const WeReadStore::Session& web, const char* code) {
  if (!weread::installed()) return Result::Rejected;
  if (!code || !*code || !web.valid()) return Result::Authentication;
  JsonDocument payload;
  payload["vid"] = web.vid;
  payload["skey"] = web.skey;
  payload["code"] = code;
  char device[32];
  snprintf(device, sizeof(device), "crosspoint-%012llx", static_cast<unsigned long long>(bobo::sys::efuse_mac()));
  payload["deviceId"] = device;
  payload["deviceType"] = 4;
  payload["deviceName"] = WeReadNativeProtocol::DEVICE_NAME;
  payload["isAutoLogout"] = 0;
  String body;
  serializeJson(payload, body);
  JsonDocument response;
  const auto loginPath = deviceLoginPath(payload.as<JsonObjectConst>());
  if (loginPath.empty()) return Result::NoMemory;
  const Result result = request(loginPath.c_str(), body.c_str(), response, &web);
  if (result != Result::Ok) return result;
  auto native = makeUniqueNoThrow<WeReadStore::Session>();
  if (!native) return Result::NoMemory;
  *native = web;
  const String nativeVid = response["vid"].as<String>();
  if (nativeVid.length() > 0 && nativeVid.length() < sizeof(native->vid)) strcpy(native->vid, nativeVid.c_str());
  const char* token = response["accessToken"] | "";
  const char* refresh = response["refreshToken"] | "";
  if (!*token || strlen(token) >= sizeof(native->skey) || strlen(refresh) >= sizeof(native->rt))
    return Result::InvalidResponse;
  strcpy(native->skey, token);
  strcpy(native->rt, (!strcmp(refresh, "None") || !strcmp(refresh, "null")) ? "" : refresh);
  LOG_INF("RDSYNC", "Device login returned credentials: ownerChanged=%u tokenLen=%u refreshLen=%u",
          strcmp(native->vid, web.vid) != 0, unsigned(strlen(native->skey)), unsigned(strlen(native->rt)));
  if (!WeReadStore::saveSession(*native)) return Result::Rejected;
  saveProfile(response.as<JsonVariantConst>(), native->vid);
  WeReadReadingSync::accountUpdated();
  return Result::Ok;
}
namespace {
// The book's record out of the whole shelf (native API, 50-500 KB): what sync
// read before 2.4, now only when the per-book read fails.
Result fetchFromShelf(const char* bookId, Remote& out, const char* expectedOwner) {
  auto parser = makeUniqueNoThrow<WeReadProtocol::RemoteProgressParser>(bookId);
  if (!parser) return Result::NoMemory;
  JsonDocument unused;
  const auto result = authenticatedRequest("/shelf/sync?onlyBookid=0&synckey=0&lectureSynckey=0", nullptr, unused,
                                           expectedOwner, parser.get());
  if (result != Result::Ok) return result;
  out = {};
  if (parser->complete()) {
    const auto& remote = parser->progress();
    out.position = {static_cast<uint32_t>(strtoul(remote.chapterUid, nullptr, 10)), remote.chapterIndex,
                    remote.chapterOffset, std::min<uint32_t>(100, static_cast<uint32_t>(remote.percent))};
    out.readingSeconds = remote.readingTime;
    out.updatedAt = remote.updateTime;
  }
  return Result::Ok;
}
// After a per-book read failed other than on the network, the shelf serves the
// reads for this long (one sync), logged once.
constexpr uint32_t kShelfFallbackMs = 10 * 60 * 1000;
std::atomic<uint32_t> shelfSince{0};
}  // namespace

Result fetch(const char* bookId, Remote& out, const char* expectedOwner) {
  if (!weread::installed()) return Result::Rejected;
  if (!WeReadCommunity::validBookId(bookId)) return Result::Rejected;
  // This book's record alone: the web reader's /web/book/getProgress (about 0.6 KB,
  // on the cookie session the upload uses) instead of the whole shelf (50-500 KB,
  // read 2-3 times per sync before 2.4). The native API's /book/getProgress
  // answers -2012 to the device token even right after /weblogin, so it is not
  // used. NATIVE_PROGRESS:<id> compares this read with the shelf's record.
  Result result = Result::Rejected;
  const uint32_t since = shelfSince.load();
  if (!since || bobo::time::millis() - since >= kShelfFallbackMs) {
    result = WeReadCompatibilitySync::readProgress(bookId, out, expectedOwner);
    if (result == Result::Network) return result;
    if (result != Result::Ok) {
      shelfSince.store(bobo::time::millis() | 1);
      LOG_INF("RDSYNC", "Per-book progress failed (result=%u): reading the whole shelf for 10 minutes",
              unsigned(result));
    }
  }
  if (result != Result::Ok) result = fetchFromShelf(bookId, out, expectedOwner);
  if (result == Result::Ok && out.position.chapterUid) {
    // An open of this book can act on it without asking again.
    WeReadStore::CloudPosition cached;
    snprintf(cached.bookId, sizeof(cached.bookId), "%s", bookId);
    cached.chapterUid = out.position.chapterUid;
    cached.chapterIndex = out.position.chapterIndex;
    cached.chapterOffset = out.position.chapterOffset;
    cached.percent = std::min<uint32_t>(100, out.position.percent);
    cached.updatedAt = out.updatedAt;
    cached.fetchedAt = WeReadStore::serverNow();
    if (cached.chapterUid) WeReadStore::storeCloudPosition(cached);
  }
  return result;
}
Result addToShelf(const char* bookId, const std::atomic<bool>* cancelled) {
  if (!weread::installed()) return Result::Rejected;
  if (!WeReadCommunity::validBookId(bookId) || (cancelled && cancelled->load())) return Result::Rejected;
  auto session = makeUniqueNoThrow<WeReadStore::Session>();
  if (!session || !WeReadStore::loadSession(*session)) return Result::Authentication;
  char body[112];
  snprintf(body, sizeof(body), "{\"bookIds\":[\"%s\"]}", bookId);
  JsonDocument response;
  auto result = authenticatedRequest("/shelf/add", body, response, session->vid);
  if (result != Result::Ok && result != Result::Network && !(cancelled && cancelled->load()))
    result = WeReadCompatibilitySync::addToShelf(bookId, session->vid, cancelled);
  if (cancelled && cancelled->load()) return Result::Network;
  auto parser = makeUniqueNoThrow<WeReadProtocol::RemoteProgressParser>(bookId);
  if (!parser) return Result::NoMemory;
  JsonDocument unused;
  const auto verified = authenticatedRequest("/shelf/sync?onlyBookid=0&synckey=0&lectureSynckey=0", nullptr, unused,
                                             session->vid, parser.get());
  if (verified == Result::Ok && parser->completeDocument() && parser->onShelf()) {
    LOG_INF("WR", "Cloud shelf addition verified: book=%s", bookId);
    return Result::Ok;
  }
  LOG_INF("WR", "Shelf addition not confirmed: book=%s send=%u verify=%u", bookId, unsigned(result),
          unsigned(verified));
  return result == Result::Ok ? Result::InvalidResponse : result;
}
// NATIVE_PROGRESS:<id> -- the read-back sync uses (the web reader's per-book record,
// or the shelf after it failed) against the same book read from the whole shelf
// (what sync downloaded before 2.4): they must agree.
void inspectProgress(const char* bookId) {
  Remote remote;
  const auto result = fetch(bookId, remote);
  LOG_INF("RDSYNC", "Cloud position: book=%s result=%u chapter=%u offset=%u progress=%u seconds=%u updated=%u", bookId,
          unsigned(result), remote.position.chapterUid, remote.position.chapterOffset, remote.position.percent,
          remote.readingSeconds, remote.updatedAt);
  auto parser = makeUniqueNoThrow<WeReadProtocol::RemoteProgressParser>(bookId);
  JsonDocument unused;
  if (!parser ||
      authenticatedRequest("/shelf/sync?onlyBookid=0&synckey=0&lectureSynckey=0", nullptr, unused, nullptr,
                           parser.get()) != Result::Ok ||
      !parser->complete()) {
    LOG_INF("RDSYNC", "Shelf position: book=%s not on the shelf", bookId);
    return;
  }
  const auto& shelf = parser->progress();
  const bool same = strtoul(shelf.chapterUid, nullptr, 10) == remote.position.chapterUid &&
                    shelf.chapterOffset == remote.position.chapterOffset &&
                    std::min<uint32_t>(100, static_cast<uint32_t>(shelf.percent)) == remote.position.percent &&
                    shelf.readingTime == remote.readingSeconds && shelf.updateTime == remote.updatedAt;
  LOG_INF("RDSYNC", "Shelf position: book=%s chapter=%s offset=%u progress=%u seconds=%u updated=%u -> %s", bookId,
          shelf.chapterUid, shelf.chapterOffset, static_cast<unsigned>(shelf.percent), shelf.readingTime,
          shelf.updateTime, same ? "MATCH" : "MISMATCH");
}
Result report(const char* bookId, const Position& position, uint32_t readingSeconds, const char* expectedOwner) {
  if (!weread::installed()) return Result::Rejected;
  if (!WeReadReadingTimePolicy::allowsReport(readingSeconds)) return Result::UnsupportedApi;
  if (!WeReadCommunity::validBookId(bookId) || !position.chapterUid || position.percent > 100 || readingSeconds > 300)
    return Result::Rejected;
  JsonDocument payload;
  payload["bookId"] = bookId;
  payload["chapterUid"] = position.chapterUid;
  payload["chapterIdx"] = position.chapterIndex;
  payload["chapterOffset"] = position.chapterOffset;
  payload["progress"] = position.percent;
  payload["readingTime"] = readingSeconds;
  String body;
  serializeJson(payload, body);
  JsonDocument response;
  return authenticatedRequest("/book/read", body.c_str(), response, expectedOwner, nullptr, false, readingSeconds);
}
}  // namespace WeReadNativeRead
