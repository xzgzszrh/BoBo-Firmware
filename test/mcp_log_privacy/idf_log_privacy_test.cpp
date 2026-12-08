// Links unmodified IDF Log V1/filter/list/cache sources. Only OS locks, ROM and
// linked-list allocation failure are supplied by the host. No HTTP or TLS I/O.
#include <esp_log.h>
#include <esp_private/log_lock.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "mcp/HttpLogPrivacy.h"

namespace {
int failures = 0;
int checks = 0;
#define CHECK(expr)                                           \
  do {                                                        \
    ++checks;                                                 \
    if (!(expr)) {                                            \
      ++failures;                                             \
      std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #expr); \
    }                                                         \
  } while (false)
std::mutex logMutex;
std::string output;
int allocations = 0;
int failAfter = -1;
bool timeoutFails = false;
int blockingLocks = 0;
constexpr const char* tags[] = {"HTTP_CLIENT",    "HTTP_AUTH", "HTTP_HEADER",     "http_utils", "transport",
                                "transport_base", "esp-tls",   "esp-tls-mbedtls", "esp_crypto", "esp-x509-crt-bundle"};
char aliases[10][2][32]{};
char churn[64][32]{};

int capture(const char* format, va_list args) {
  va_list copy;
  va_copy(copy, args);
  const int count = std::vsnprintf(nullptr, 0, format, copy);
  va_end(copy);
  CHECK(count >= 0);
  if (count >= 0) {
    std::vector<char> buffer(static_cast<size_t>(count) + 1);
    std::vsnprintf(buffer.data(), buffer.size(), format, args);
    output += buffer.data();
  }
  return count;
}
void emit(const char* tag) {
  for (int level = ESP_LOG_ERROR; level <= ESP_LOG_VERBOSE; ++level)
    esp_log_write(static_cast<esp_log_level_t>(level), tag, "%s",
                  "https://USER_SECRET:PASS_SECRET@HOST_SECRET.invalid/PATH_SECRET?code=QUERY_SECRET "
                  "Authorization: HEADER_SECRET BODY_SECRET RESPONSE_SECRET DID_SECRET");
}
void reset() {
  timeoutFails = false;
  failAfter = -1;
  // Test fixture reset only. Production must NEVER use a wildcard setter.
  esp_log_level_set("*", ESP_LOG_VERBOSE);
  output.clear();
  allocations = 0;
}
}  // namespace

extern "C" {
void esp_log_impl_lock() {
  logMutex.lock();
  ++blockingLocks;
}
bool esp_log_impl_lock_timeout() {
  if (timeoutFails) return false;
  logMutex.lock();
  return true;
}
void esp_log_impl_unlock() { logMutex.unlock(); }
// Only log_linked_list.c is compiled with malloc mapped to this function.
void* privacyTestMalloc(size_t size) {
  ++allocations;
  if (failAfter == 0) return nullptr;
  if (failAfter > 0) --failAfter;
  return std::malloc(size);
}
}

int main() {
  // Sink capture is TEST-ONLY. The production policy never intercepts vprintf.
  const auto previous = esp_log_set_vprintf(capture);
  for (size_t i = 0; i < 10; ++i)
    for (auto& alias : aliases[i]) std::strcpy(alias, tags[i]);

  reset();
  for (const auto& pair : aliases) {
    emit(pair[0]);
    emit(pair[1]);  // same text, different pointers: both cache entries are warm
  }
  CHECK(output.find("SECRET") != std::string::npos);
  output.clear();
  CHECK(mcp::ensureHttpLogPrivacy());
  CHECK(allocations == 10);
  CHECK(esp_log_get_default_level() == ESP_LOG_VERBOSE);
  for (size_t i = 0; i < 10; ++i) {
    for (const auto& alias : aliases[i]) {
      CHECK(esp_log_level_get(alias) == ESP_LOG_NONE);
      emit(alias);
    }
    emit(tags[i]);
  }
  CHECK(output.empty());
  const int allocated = allocations;
  CHECK(mcp::ensureHttpLogPrivacy());
  CHECK(allocations == allocated);  // no new nodes on repeated requests

  for (size_t i = 0; i < 64; ++i) {
    std::snprintf(churn[i], sizeof(churn[i]), "unrelated-%u", static_cast<unsigned>(i));
    CHECK(esp_log_level_get(churn[i]) == ESP_LOG_VERBOSE);
  }
  for (const auto& pair : aliases) {
    emit(pair[0]);
    emit(pair[1]);
  }
  CHECK(output.empty());  // cache eviction still resolves to the persistent policy
  esp_log_write(ESP_LOG_INFO, "UNRELATED", "unrelated diagnostic retained");
  CHECK(output == "unrelated diagnostic retained");

  for (int failedNode = 0; failedNode < 10; ++failedNode) {
    reset();
    failAfter = failedNode;
    timeoutFails = true;
    const int beforeLocks = blockingLocks;
    CHECK(!mcp::ensureHttpLogPrivacy());
    CHECK(blockingLocks > beforeLocks);  // no timeout-NONE false success
    CHECK(output.empty());
    failAfter = -1;
    CHECK(mcp::ensureHttpLogPrivacy());  // recovery after allocator becomes usable
  }

  reset();
  CHECK(mcp::ensureHttpLogPrivacy());
  esp_log_level_set(tags[0], ESP_LOG_VERBOSE);  // only between requests
  emit(tags[0]);
  CHECK(output.find("SECRET") != std::string::npos);
  output.clear();
  CHECK(mcp::ensureHttpLogPrivacy());
  emit(tags[0]);
  CHECK(output.empty());
  reset();  // release real IDF list allocations before leak detection
  esp_log_set_vprintf(previous);
  std::printf("Real IDF Log V1: %d checks, %d failures (aliases, eviction, OOM, recovery, unrelated logs)\n", checks,
              failures);
  return failures ? 1 : 0;
}
