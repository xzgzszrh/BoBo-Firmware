#include "KOReaderSyncClient.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>
#include <esp_wifi.h>

#include <cmath>
#include <string>
#include <utility>

namespace {
// Records are a few hundred bytes; anything far larger is not a kosync answer.
constexpr size_t kMaxResponse = 4096;
constexpr uint32_t kTimeoutMs = 15000;
constexpr int kNoResponse = -1;
constexpr int kOutOfMemory = -2;

// Modem sleep adds seconds to a handshake; off for the request, then restored.
struct PowerSaveOff {
  wifi_ps_type_t previous = WIFI_PS_MIN_MODEM;
  PowerSaveOff() {
    if (esp_wifi_get_ps(&previous) != ESP_OK) previous = WIFI_PS_MIN_MODEM;
    esp_wifi_set_ps(WIFI_PS_NONE);
  }
  ~PowerSaveOff() {
    if (previous != WIFI_PS_NONE) esp_wifi_set_ps(previous);
  }
  PowerSaveOff(const PowerSaveOff&) = delete;
  PowerSaveOff& operator=(const PowerSaveOff&) = delete;
};

uint32_t timestampOf(JsonVariantConst value) {
  const double t = value | 0.0;
  return t > 0 && t < 4294967295.0 ? static_cast<uint32_t>(t) : 0;
}
}  // namespace

KOReaderSyncClient::KOReaderSyncClient(KOReaderAccount account) : account_(std::move(account)) {}

KOReaderSyncClient::~KOReaderSyncClient() {
  if (http_) http_->end();
}

// One request on the job's connection. HTTP status, kNoResponse or kOutOfMemory.
int KOReaderSyncClient::send(const char* method, const std::string& path, const std::string& body,
                             const bool authenticated, std::string& out) {
  out.clear();
  if (!http_) {
    // ~1 KB of client state (two transports, header vectors): heap, not stack.
    http_ = makeUniqueNoThrow<freeink::SecureHttpClient>();
    if (!http_) {
      LOG_ERR("KOSync", "OOM: HTTPS client");
      return kOutOfMemory;
    }
    // No CA bundle ships with the transport (as for every SecureNet consumer):
    // the traffic is encrypted, the peer is not verified.
    http_->setInsecure();
    http_->setUserAgent("BoBoOS-KOSync");
    http_->setTimeout(kTimeoutMs);
  }
  if (!http_->begin(account_.baseUrl + path)) {
    LOG_ERR("KOSync", "Bad server URL: %s", account_.baseUrl.c_str());
    return kNoResponse;
  }
  http_->addHeader("Accept", "application/vnd.koreader.v1+json");
  if (authenticated) {
    http_->addHeader("x-auth-user", account_.username);
    http_->addHeader("x-auth-key", account_.key);
  }
  if (!body.empty()) http_->addHeader("Content-Type", "application/json");

  PowerSaveOff powerSave;
  bool overflow = false;
  const int status = http_->sendRequest(method, reinterpret_cast<const uint8_t*>(body.data()), body.size(),
                                        [&](const uint8_t* data, const size_t len) {
                                          if (out.size() + len > kMaxResponse) {
                                            overflow = true;
                                            return false;
                                          }
                                          out.append(reinterpret_cast<const char*>(data), len);
                                          return true;
                                        });
  LOG_DBG("KOSync", "%s %s -> %d (%u bytes)", method, path.c_str(), status, static_cast<unsigned>(out.size()));
  if (status < 0) return kNoResponse;
  if (overflow) {
    LOG_ERR("KOSync", "Response over %u bytes", static_cast<unsigned>(kMaxResponse));
    out.clear();
  }
  return status;
}

KOReaderSyncClient::Error KOReaderSyncClient::transportError(const int status) const {
  return status == kOutOfMemory ? LOW_MEMORY : NETWORK_ERROR;
}

KOReaderSyncClient::Error KOReaderSyncClient::authenticate() {
  if (account_.username.empty() || account_.key.empty()) return NO_CREDENTIALS;
  std::string out;
  lastHttp_ = send("GET", "/users/auth", "", true, out);
  if (lastHttp_ < 0) return transportError(lastHttp_);
  // Any 2xx: kosync-compatible servers differ (Spring ones answer 204).
  if (lastHttp_ >= 200 && lastHttp_ < 300) return OK;
  if (lastHttp_ == 401 || lastHttp_ == 403) return AUTH_FAILED;
  return SERVER_ERROR;
}

KOReaderSyncClient::Error KOReaderSyncClient::createUser() {
  if (account_.username.empty() || account_.key.empty()) return NO_CREDENTIALS;
  JsonDocument doc;
  doc["username"] = account_.username.c_str();
  // kosync registers the key, never the password.
  doc["password"] = account_.key.c_str();
  std::string body;
  serializeJson(doc, body);
  std::string out;
  lastHttp_ = send("POST", "/users/create", body, false, out);
  if (lastHttp_ < 0) return transportError(lastHttp_);
  if (lastHttp_ >= 200 && lastHttp_ < 300) return OK;
  if (lastHttp_ == 402 || lastHttp_ == 409) return USER_EXISTS;
  return SERVER_ERROR;
}

KOReaderSyncClient::Error KOReaderSyncClient::getProgress(const std::string& document, KOReaderProgress& result) {
  if (account_.username.empty() || account_.key.empty()) return NO_CREDENTIALS;
  std::string out;
  lastHttp_ = send("GET", "/syncs/progress/" + document, "", true, out);
  if (lastHttp_ < 0) return transportError(lastHttp_);
  if (lastHttp_ == 401 || lastHttp_ == 403) return AUTH_FAILED;
  // 404 and 204 (Spring servers), or the reference server's {}: no record.
  if (lastHttp_ == 404 || lastHttp_ == 204) return NOT_FOUND;
  if (lastHttp_ < 200 || lastHttp_ >= 300) return SERVER_ERROR;

  JsonDocument doc;
  if (out.empty()) return NOT_FOUND;
  if (deserializeJson(doc, out) != DeserializationError::Ok) {
    LOG_ERR("KOSync", "Progress answer is not JSON");
    return JSON_ERROR;
  }
  JsonVariantConst progress = doc["progress"];
  JsonVariantConst percentage = doc["percentage"];
  if (progress.isNull() && percentage.isNull()) return NOT_FOUND;

  result = KOReaderProgress{};
  result.document = document;
  if (progress.is<const char*>()) {
    result.progress = progress.as<const char*>();
  } else if (!progress.isNull()) {
    // Paged documents send a page number.
    result.progress = std::to_string(progress.as<long>());
  }
  const float pct = percentage | 0.0f;
  result.percentage = std::isfinite(pct) ? std::fmin(1.0f, std::fmax(0.0f, pct)) : 0.0f;
  result.device = doc["device"] | "";
  result.deviceId = doc["device_id"] | "";
  result.timestamp = timestampOf(doc["timestamp"]);
  return OK;
}

KOReaderSyncClient::Error KOReaderSyncClient::updateProgress(const KOReaderProgress& progress, uint32_t* timestamp) {
  if (timestamp) *timestamp = 0;
  if (account_.username.empty() || account_.key.empty()) return NO_CREDENTIALS;
  JsonDocument doc;
  doc["document"] = progress.document.c_str();
  doc["progress"] = progress.progress.c_str();
  doc["percentage"] = progress.percentage;
  doc["device"] = account_.deviceName.c_str();
  doc["device_id"] = account_.deviceId.c_str();
  std::string body;
  serializeJson(doc, body);
  std::string out;
  lastHttp_ = send("PUT", "/syncs/progress", body, true, out);
  if (lastHttp_ < 0) return transportError(lastHttp_);
  if (lastHttp_ == 401 || lastHttp_ == 403) return AUTH_FAILED;
  // Any 2xx accepts it (Spring servers answer 201/204).
  if (lastHttp_ < 200 || lastHttp_ >= 300) return SERVER_ERROR;
  if (timestamp && !out.empty()) {
    JsonDocument answer;
    if (deserializeJson(answer, out) == DeserializationError::Ok) *timestamp = timestampOf(answer["timestamp"]);
  }
  return OK;
}

const char* KOReaderSyncClient::errorName(const Error error) {
  switch (error) {
    case OK:
      return "ok";
    case NO_CREDENTIALS:
      return "no-credentials";
    case NETWORK_ERROR:
      return "network";
    case AUTH_FAILED:
      return "auth-failed";
    case SERVER_ERROR:
      return "server";
    case JSON_ERROR:
      return "bad-json";
    case NOT_FOUND:
      return "not-found";
    case LOW_MEMORY:
      return "low-memory";
    case USER_EXISTS:
      return "user-exists";
  }
  return "unknown";
}
