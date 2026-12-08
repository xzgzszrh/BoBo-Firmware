#include "HttpLogPrivacy.h"

#include <esp_idf_version.h>
#include <esp_log_level.h>
#include <esp_private/log_lock.h>
#include <sdkconfig.h>

// Internal IDF API, audited in the exact versions gated below. The cache API
// header is not exported by the prebuilt Arduino core; its symbol is exported.
extern "C" void esp_log_cache_clean(void);

namespace mcp {

bool ensureHttpLogPrivacy() {
  // These exact stacks use normal tag-filtered IDF logs, including URL-bearing
  // ERROR logs. New framework versions/configurations require a fresh audit.
#if defined(ESP_PLATFORM) &&                                                                                \
    ((CONFIG_IDF_TARGET_ESP32S3 && ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(5, 5, 5)) ||                      \
     (CONFIG_IDF_TARGET_ESP32S31 && ESP_IDF_VERSION == ESP_IDF_VERSION_VAL(6, 1, 0))) &&                    \
    CONFIG_LOG_VERSION == 1 && CONFIG_LOG_DYNAMIC_LEVEL_CONTROL &&                                          \
    ((CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST && CONFIG_LOG_TAG_LEVEL_CACHE_BINARY_MIN_HEAP &&      \
      CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_SIZE == 31) ||                                                        \
     CONFIG_LOG_TAG_LEVEL_IMPL_LINKED_LIST) &&                                                              \
    !CONFIG_LOG_TAG_LEVEL_IMPL_NONE && CONFIG_ESP_TLS_USING_MBEDTLS && CONFIG_MBEDTLS_CERTIFICATE_BUNDLE && \
    !CONFIG_ESP_TLS_CUSTOM_STACK && !CONFIG_ESP_TLS_INSECURE && !CONFIG_MBEDTLS_DEBUG && !CONFIG_LWIP_DEBUG
  static constexpr const char* tags[] = {"HTTP_CLIENT", "HTTP_AUTH",          "HTTP_HEADER", "http_utils",
                                         "transport",   "transport_base",     "esp-tls",     "esp-tls-mbedtls",
                                         "esp_crypto",  "esp-x509-crt-bundle"};
  // IDF allocates one bounded list entry on the first set per tag. Repeated
  // calls update existing entries. Never use "*", master-level or vprintf hooks.
  for (const char* tag : tags) esp_log_level_set(tag, ESP_LOG_NONE);
#if CONFIG_LOG_TAG_LEVEL_IMPL_CACHE_AND_LINKED_LIST
  // The cache keys by pointer; set_level updates only the first same-text entry.
  // Discard stale aliases atomically under IDF's own log lock. Other tags keep
  // their configured levels; this only invalidates the lookup acceleration.
  esp_log_impl_lock();
  esp_log_cache_clean();
  esp_log_impl_unlock();
#endif
  // set() returns void and can silently fail on OOM. Use the non-timeout get():
  // the timeout variant returns NONE on lock contention, a false success here.
  for (const char* tag : tags) {
    if (esp_log_level_get(tag) != ESP_LOG_NONE) return false;
  }
  // Do not restore: concurrent requests must not reopen a content-log window.
  return true;
#else
  return false;
#endif
}

}  // namespace mcp
