#include <Logging.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log_level.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "mcp/HttpLogPrivacy.h"
#include "mcp/McpHttp.h"

struct TestHttpClient {};
TestWiFi WiFi;

namespace {
int failures = 0;
int scenarios = 0;
#define CHECK(condition)                                                \
  do {                                                                  \
    if (!(condition)) {                                                 \
      std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
      ++failures;                                                       \
    }                                                                   \
  } while (false)

constexpr const char* protectedTags[] = {"HTTP_CLIENT", "HTTP_AUTH",          "HTTP_HEADER", "http_utils",
                                         "transport",   "transport_base",     "esp-tls",     "esp-tls-mbedtls",
                                         "esp_crypto",  "esp-x509-crt-bundle"};

struct State {
  std::string logs;
  std::map<std::string, esp_log_level_t> levels;
  std::vector<std::string> setTags;
  std::string failTag;
  bool badReadback = false;
  int getCalls = 0;
  int downstreamAttempts = 0;
  int tlsCalls = 0;
  bool logLocked = false;
  int cacheClears = 0;
  size_t freeBytes = 64 * 1024;
  size_t blockBytes = 32 * 1024;
  bool allocFails = false;
  bool initFails = false;
  int openError = ESP_OK;
  int writeFailsAt = -1;
  int writeFailure = -1;
  bool headersFail = false;
  int readFailsAt = -1;
  int status = 200;
  std::string response = R"({"access_token":"RESPONSE_SECRET","did":"DID_SECRET","value":"PROPERTY_SECRET"})";
  std::string contentType = "application/json; secret=CONTENT_TYPE_SECRET";
  std::string sessionId = "SESSION_SECRET";
  esp_http_client_config_t config{};
  std::string url;
  std::vector<mcp::HttpHeader> headers;
  std::string written;
  size_t received = 0;
  int initCalls = 0;
  int writeCalls = 0;
  int readCalls = 0;
  int closeCalls = 0;
  int cleanupCalls = 0;
  int liveBuffers = 0;
  int bufferAllocations = 0;
  int openLength = -1;
} state;
TestHttpClient client;

const std::vector<mcp::HttpHeader> headers = {{"Authorization", "Bearer HEADER_SECRET"},
                                              {"Cookie", "serviceToken=COOKIE_SECRET"},
                                              {"HEADER_NAME_SECRET", "HEADER_VALUE_SECRET"}};
const std::string body = R"({"refresh_token":"BODY_SECRET","did":"REQUEST_DID_SECRET"})";

void reset() {
  CHECK(state.liveBuffers == 0);
  state = State{};
  WiFi.result = WL_CONNECTED;
  ++scenarios;
}

void checkPrivacy() {
  CHECK(!state.logLocked);
  CHECK(state.logs.find("SECRET") == std::string::npos);
  CHECK(state.logs.find("https://") == std::string::npos);
  CHECK(state.logs.find("example.invalid") == std::string::npos);
  CHECK(state.logs.find("access_token") == std::string::npos);
  CHECK(state.logs.find("refresh_token") == std::string::npos);
  CHECK(state.logs.find("Authorization") == std::string::npos);
  CHECK(state.logs.find("Cookie") == std::string::npos);
  CHECK(state.logs.find("\r") == std::string::npos);
  CHECK(state.liveBuffers == 0);
}

void expectFailure(const std::string& url, const char* expected, bool initialized = true, const char* method = "POST") {
  mcp::HttpResponse response;
  CHECK(!mcp::httpRequest(method, url, headers, body, 4096, 20000, response));
  CHECK(!state.logs.empty());
  CHECK(state.logs.find(expected) != std::string::npos);
  CHECK(state.closeCalls == (initialized ? 1 : 0));
  CHECK(state.cleanupCalls == (initialized ? 1 : 0));
  checkPrivacy();
}

void testUrlAndFailureMatrix() {
  // Synthetic inputs only. No URL parsing/redaction in the logger: all components
  // must stay private, including invalid authority/user-info and encoded queries.
  const std::vector<std::string> urls = {
      "https://example.invalid/oauth?code=CODE_SECRET&access_token=TOKEN_SECRET&refresh_token=REFRESH_SECRET",
      "https://USER_SECRET:PASS_SECRET@example.invalid/PATH_SECRET?opaque=QUERY_SECRET#FRAGMENT_SECRET",
      "https://example.invalid/path/CODE_SECRET",
      "https://example.invalid/?%63ode=ENCODED_SECRET&code=DUPLICATE_SECRET&code=SECOND_SECRET",
      "https://USER_SECRET@@example.invalid/PATH_SECRET?token=TOKEN_SECRET",
      "https://[BROKEN_SECRET/path?code=CODE_SECRET",
      "https://example.invalid/\r\nINJECTED_SECRET?code=CODE_SECRET",
      "https://HOST_SECRET.invalid/PATH_SECRET",
      "https://example.invalid/" + std::string(8192, 'x') + "LONG_SECRET"};
  for (const auto& url : urls) {
    reset();
    state.initFails = true;
    expectFailure(url, "client initialization", false);

    reset();
    state.openError = -123;
    expectFailure(url, "stage=connect, status=0, open_error=-123");
    CHECK(state.url == url);

    reset();
    state.writeFailsAt = 1;  // fail after part of a secret request body was sent
    expectFailure(url, "stage=write");
    CHECK(!state.written.empty() && state.written.size() < body.size());

    reset();
    state.writeFailsAt = 0;
    state.writeFailure = 0;
    expectFailure(url, "stage=write");

    reset();
    state.headersFail = true;
    expectFailure(url, "stage=headers");

    reset();
    state.readFailsAt = 2;  // partial response must also remain private
    state.status = 503;
    expectFailure(url, "stage=read, status=503");
    CHECK(state.received > 0);

    reset();
    int status = 0;
    const mcp::DataFn abort = [](const uint8_t*, size_t) { return false; };
    CHECK(!mcp::httpStream("GET", url, headers, "", 20000, abort, {}, status));
    CHECK(state.logs.find("HTTP GET failed (stage=callback, status=200") != std::string::npos);
    CHECK(state.closeCalls == 1 && state.cleanupCalls == 1);
    checkPrivacy();
  }
}

void testPreflightFailures() {
  const std::string url = "https://example.invalid/PATH_SECRET?code=CODE_SECRET";
  for (const char* method : {"GET\r\nMETHOD_SECRET", "POST METHOD_SECRET", "METHOD_SECRET", "get", ""}) {
    reset();
    expectFailure(url, "unsupported HTTP method", false, method);
    CHECK(state.initCalls == 0);
  }
  reset();
  expectFailure(url, "unsupported HTTP method", false, nullptr);
  CHECK(state.initCalls == 0);

  reset();
  expectFailure("http://example.invalid/SCHEME_SECRET", "HTTPS required", false);
  CHECK(state.initCalls == 0);

  reset();
  WiFi.result = 0;
  expectFailure(url, "wifi disconnected", false);
  CHECK(state.initCalls == 0);

  reset();
  state.freeBytes = 100;
  expectFailure(url, "not enough internal RAM", false);
  CHECK(state.initCalls == 0);

  reset();
  state.blockBytes = 100;
  expectFailure(url, "not enough internal RAM", false);
  CHECK(state.initCalls == 0);

  reset();
  state.allocFails = true;
  expectFailure(url, "buffer allocation", false);
  CHECK(state.initCalls == 0);
}

void testResponseAndTransportPreserved() {
  const std::string url = "https://USER_SECRET:PASS_SECRET@example.invalid/PATH_SECRET?code=CODE_SECRET";
  for (const int status : {200, 302, 400, 401, 403, 429, 500}) {
    for (const char* method : {"GET", "POST"}) {
      for (const size_t cap : {size_t{0}, size_t{12}, size_t{4096}}) {
        reset();
        state.status = status;
        mcp::HttpResponse response;
        response.body = "STALE_SECRET";
        response.status = -1;
        response.truncated = true;
        CHECK(mcp::httpRequest(method, url, headers, body, cap, 12345, response));
        CHECK(response.status == status);
        CHECK(response.body == state.response.substr(0, cap));
        CHECK(response.truncated == (state.response.size() > cap));
        CHECK(response.contentType == state.contentType);
        CHECK(response.sessionId == state.sessionId);
        CHECK(state.written == body);
        CHECK(state.url == url);
        CHECK(state.config.method == (!std::strcmp(method, "POST") ? HTTP_METHOD_POST : HTTP_METHOD_GET));
        CHECK(state.config.timeout_ms == 12345);
        CHECK(state.config.crt_bundle_attach == esp_crt_bundle_attach);
        CHECK(!state.config.keep_alive_enable);
        CHECK(state.headers.size() == headers.size() + 1);
        for (size_t i = 0; i < headers.size(); ++i) {
          CHECK(state.headers[i + 1].name == headers[i].name);
          CHECK(state.headers[i + 1].value == headers[i].value);
        }
        CHECK(state.closeCalls == 1 && state.cleanupCalls == 1);
        checkPrivacy();
      }
    }
  }
}
// Streamed bodies: chunks of at most 2 KB through the one PSRAM buffer, the
// exact Content-Length, and aborted/short bodies failing as stage=body.
void testStreamBody() {
  const std::string url = "https://HOST_SECRET.invalid/PATH_SECRET?code=CODE_SECRET";
  std::string source;
  for (int i = 0; source.size() < 5000; ++i) source += "BODY_SECRET_" + std::to_string(i);
  source.resize(5000);
  for (const size_t length : {size_t{0}, size_t{1}, size_t{2048}, size_t{2049}, size_t{5000}}) {
    reset();
    std::vector<size_t> caps;
    size_t offset = 0;
    const mcp::BodyFn body = [&](uint8_t* buf, const size_t cap) {
      CHECK(state.liveBuffers == 1);
      caps.push_back(cap);
      const size_t n = std::min(cap, length - offset);
      std::memcpy(buf, source.data() + offset, n);
      offset += n;
      return static_cast<int>(n);
    };
    int status = 0;
    std::string reply;
    const mcp::DataFn onData = [&](const uint8_t* data, const size_t len) {
      reply.append(reinterpret_cast<const char*>(data), len);
      return true;
    };
    CHECK(mcp::httpStreamBody("POST", url, headers, length, body, 45000, onData, {}, status));
    CHECK(status == 200 && reply == state.response);
    CHECK(state.openLength == static_cast<int>(length));
    CHECK(state.written == source.substr(0, length));
    CHECK(state.bufferAllocations == 1);
    CHECK(state.config.timeout_ms == 45000);
    CHECK(caps.size() == (length + 2047) / 2048);
    for (size_t i = 0; i < caps.size(); ++i) CHECK(caps[i] == std::min<size_t>(2048, length - i * 2048));
    CHECK(state.closeCalls == 1 && state.cleanupCalls == 1);
    checkPrivacy();
  }

  for (const int ending : {-1, 0}) {
    reset();
    int calls = 0;
    const mcp::BodyFn body = [&](uint8_t* buf, const size_t cap) {
      if (calls++) return ending;  // abort (or run dry) after one full chunk
      std::memcpy(buf, source.data(), cap);
      return static_cast<int>(cap);
    };
    int status = 0;
    CHECK(!mcp::httpStreamBody("POST", url, headers, 5000, body, 45000, {}, {}, status));
    CHECK(state.logs.find("HTTP POST failed (stage=body, status=0") != std::string::npos);
    CHECK(state.written == source.substr(0, 2048) && state.readCalls == 0);
    CHECK(state.closeCalls == 1 && state.cleanupCalls == 1);
    checkPrivacy();
  }

  reset();
  const mcp::BodyFn overfill = [](uint8_t*, const size_t cap) { return static_cast<int>(cap) + 1; };
  int status = 0;
  CHECK(!mcp::httpStreamBody("POST", url, headers, 100, overfill, 45000, {}, {}, status));
  CHECK(state.logs.find("stage=body") != std::string::npos && state.written.empty());
  checkPrivacy();

  reset();
  CHECK(!mcp::httpStreamBody("POST", url, headers, 100, nullptr, 45000, {}, {}, status));
  CHECK(state.logs.find("stage=body") != std::string::npos && state.written.empty());
  checkPrivacy();
}

void downstreamLog(const char* tag, const std::string& payload) {
  // Deliberately attempts raw content logging at ERROR through VERBOSE.
  for (int severity = ESP_LOG_ERROR; severity <= ESP_LOG_VERBOSE; ++severity) {
    ++state.downstreamAttempts;
    if (esp_log_level_get(tag) >= severity) privacyTestLog(tag, "%s", payload.c_str());
  }
}

void testPolicy() {
  reset();
  downstreamLog("HTTP_CLIENT", body);
  CHECK(state.logs.find("BODY_SECRET") != std::string::npos);  // detector positive control

  for (const char* tag : protectedTags) {
    reset();
    state.failTag = tag;  // IDF's void setter silently fails, e.g. list-node OOM
    CHECK(!mcp::ensureHttpLogPrivacy());
    CHECK(state.setTags.size() == 10);
    expectFailure("https://HOST_SECRET.invalid/PATH_SECRET", "log privacy unavailable", false);
    CHECK(state.initCalls == 0 && state.tlsCalls == 0);
    CHECK(state.downstreamAttempts == 0);
  }

  reset();
  state.badReadback = true;
  expectFailure("https://HOST_SECRET.invalid/", "log privacy unavailable", false);
  CHECK(state.initCalls == 0 && state.tlsCalls == 0);

  for (const char* tag : protectedTags) {
    reset();
    state.levels["UNRELATED"] = ESP_LOG_DEBUG;
    CHECK(mcp::ensureHttpLogPrivacy());
    CHECK(state.setTags.size() == 10);
    CHECK(state.getCalls == 10);
#if CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST
    CHECK(state.cacheClears == 1);
#else
    CHECK(state.cacheClears == 0);
#endif
    for (size_t i = 0; i < 10; ++i) CHECK(state.setTags[i] == protectedTags[i]);
    // A successful capability check must not be cached by the next request.
    state.levels[tag] = ESP_LOG_VERBOSE;
    mcp::HttpResponse response;
    CHECK(mcp::httpRequest("POST", "https://HOST_SECRET.invalid/PATH_SECRET", headers, body, 4096, 12345, response));
    CHECK(state.setTags.size() == 20);
    CHECK(state.levels["UNRELATED"] == ESP_LOG_DEBUG);
    CHECK(esp_log_level_get("ANOTHER_UNRELATED") == ESP_LOG_VERBOSE);
    CHECK(state.downstreamAttempts > 0);
    for (const char* protectedTag : protectedTags) CHECK(esp_log_level_get(protectedTag) == ESP_LOG_NONE);
    checkPrivacy();
  }
}

void testUnsupportedBuild() {
  reset();
  CHECK(!mcp::ensureHttpLogPrivacy());
  expectFailure("https://HOST_SECRET.invalid/?code=CODE_SECRET", "log privacy unavailable", false);
  CHECK(state.initCalls == 0 && state.tlsCalls == 0);
  CHECK(state.setTags.empty() && state.getCalls == 0);
  CHECK(state.cacheClears == 0);
  CHECK(state.downstreamAttempts == 0);
}
}  // namespace

extern "C" void esp_log_impl_lock() {
  CHECK(!state.logLocked);
  state.logLocked = true;
}
extern "C" void esp_log_impl_unlock() {
  CHECK(state.logLocked);
  state.logLocked = false;
}
extern "C" void esp_log_cache_clean() {
  CHECK(state.logLocked);
  ++state.cacheClears;
}

void esp_log_level_set(const char* tag, esp_log_level_t level) {
  CHECK(std::find_if(std::begin(protectedTags), std::end(protectedTags),
                     [tag](const char* allowed) { return !std::strcmp(tag, allowed); }) != std::end(protectedTags));
  CHECK(level == ESP_LOG_NONE);
  state.setTags.emplace_back(tag);
  if (state.failTag != tag) state.levels[tag] = level;
}
esp_log_level_t esp_log_level_get(const char* tag) {
  ++state.getCalls;
  if (state.badReadback) return ESP_LOG_ERROR;
  const auto found = state.levels.find(tag);
  return found == state.levels.end() ? ESP_LOG_VERBOSE : found->second;
}

void privacyTestLog(const char* origin, const char* format, ...) {
  va_list args;
  va_start(args, format);
  va_list copy;
  va_copy(copy, args);
  const int count = std::vsnprintf(nullptr, 0, format, copy);
  va_end(copy);
  CHECK(count >= 0);
  if (count >= 0) {
    // Do not truncate: a secret after a long prefix must still fail the test.
    std::vector<char> text(static_cast<size_t>(count) + 1);
    std::vsnprintf(text.data(), text.size(), format, args);
    state.logs += std::string(origin) + ": " + text.data() + "\n";
  }
  va_end(args);
}

size_t heap_caps_get_free_size(uint32_t) { return state.freeBytes; }
size_t heap_caps_get_largest_free_block(uint32_t) { return state.blockBytes; }
void* heap_caps_malloc(size_t bytes, uint32_t) {
  if (state.allocFails) return nullptr;
  void* p = std::malloc(bytes);
  if (p) ++state.liveBuffers;
  if (p) ++state.bufferAllocations;
  return p;
}
void heap_caps_free(void* p) {
  if (p) --state.liveBuffers;
  std::free(p);
}
void useExternalTlsMemory() { ++state.tlsCalls; }
esp_err_t esp_crt_bundle_attach(void*) { return ESP_OK; }
esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t* config) {
  ++state.initCalls;
  for (const char* tag : protectedTags) downstreamLog(tag, config->url);
  state.config = *config;
  state.url = config->url;
  return state.initFails ? nullptr : &client;
}
esp_err_t esp_http_client_set_header(esp_http_client_handle_t, const char* name, const char* value) {
  downstreamLog("HTTP_CLIENT", std::string(name) + ": " + value);
  state.headers.push_back({name, value});
  return ESP_OK;
}
esp_err_t esp_http_client_open(esp_http_client_handle_t, int length) {
  state.openLength = length;
  return state.openError;
}
int esp_http_client_write(esp_http_client_handle_t, const char* data, int bytes) {
  downstreamLog("esp-tls-mbedtls", std::string(data, static_cast<size_t>(bytes)));
  if (state.writeCalls++ == state.writeFailsAt) return state.writeFailure;
  const int count = std::min(bytes, 7);
  state.written.append(data, static_cast<size_t>(count));
  return count;
}
int64_t esp_http_client_fetch_headers(esp_http_client_handle_t) {
  if (state.headersFail) return -1;
  for (const auto& h : std::vector<mcp::HttpHeader>{{"Content-Type", state.contentType},
                                                    {"Mcp-Session-Id", state.sessionId},
                                                    {"Set-Cookie", "RESPONSE_COOKIE_SECRET"}}) {
    esp_http_client_event_t event{HTTP_EVENT_ON_HEADER, state.config.user_data, h.name.c_str(), h.value.c_str()};
    CHECK(state.config.event_handler(&event) == ESP_OK);
  }
  return static_cast<int64_t>(state.response.size());
}
int esp_http_client_get_status_code(esp_http_client_handle_t) { return state.status; }
int esp_http_client_read(esp_http_client_handle_t, char* data, int bytes) {
  downstreamLog("HTTP_CLIENT", state.response);
  if (state.readCalls++ == state.readFailsAt) return -1;
  const size_t count = std::min({size_t{17}, static_cast<size_t>(bytes), state.response.size() - state.received});
  std::memcpy(data, state.response.data() + state.received, count);
  state.received += count;
  return static_cast<int>(count);
}
esp_err_t esp_http_client_close(esp_http_client_handle_t) {
  ++state.closeCalls;
  return ESP_OK;
}
esp_err_t esp_http_client_cleanup(esp_http_client_handle_t) {
  ++state.cleanupCalls;
  return ESP_OK;
}

int main() {
  if (PRIVACY_EXPECT_SUPPORTED) {
    testUrlAndFailureMatrix();
    testPreflightFailures();
    testResponseAndTransportPreserved();
    testStreamBody();
    testPolicy();
  } else {
    testUnsupportedBuild();
  }
  std::printf("McpHttp log privacy: %d scenarios, %d failures (all log levels captured)\n", scenarios, failures);
  return failures ? 1 : 0;
}
