#pragma once

// Private helpers shared by the WeReadClient*.cpp translation units. Include
// only from inside their ENABLE_CHINESE_VERSION blocks.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "WeReadClient.h"
#include "WeReadNativeProtocol.h"
#include "WeReadProtocol.h"
#include "WeReadStore.h"

namespace WeReadClient {

// Download job that currently owns the shared book work area.
extern std::atomic<Operation*> contentOwner;

constexpr const char* kApiHost = WeReadNativeProtocol::HOST;
constexpr const char* kDefaultReferer = "https://weread.qq.com/";
constexpr const char* kUserAgent = WeReadNativeProtocol::USER_AGENT;
constexpr int kRequestTimeoutMs = 20000;
constexpr unsigned long kNetworkRetryBaseMs = 1000;
constexpr size_t kMaxImageBytes = 4 * 1024 * 1024;

struct ResponseSink {
  void* ctx;
  bool (*reset)(void* ctx);
  bool (*write)(void* ctx, const uint8_t* data, size_t len);
  bool (*finish)(void* ctx);
  Error writeError;
};

bool noOpFinish(void*);

void logMemory(const char* phase);
void logJobComplete();

bool equalsIgnoreCase(const char* left, const char* right);
const char* imageTypeName(WeReadProtocol::ImageType type);

inline void copyDecoded(const char* value, const size_t len, char* dest, const size_t capacity) {
  WeReadProtocol::decodeJsonString(value, len, dest, capacity);
}

// Folds one `wr_*` Set-Cookie header into the runtime cookie jar. Returns
// false only when a WeRead cookie had to be rejected.
bool absorbSetCookie(const char* headerName, const char* headerValue, char* cookie, size_t cookieSize);

WeReadProtocol::ImageType imageTypeFromHref(const char* href);
bool validImageFile(const std::string& path, WeReadProtocol::ImageType type);
const char* coverSourceName(WeReadProtocol::ImageType type);
WeReadProtocol::ImageType findCoverSource(const std::string& bookDir, std::string& path);

void removeIfExists(const std::string& path);
// Reader cache directory the EPUB reader derives from a book path.
std::string epubCachePath(const std::string& bookPath);
void cleanupTransient(const std::string& bookDir, const std::string& finalPartPath);
void cleanupDetailTransient(const std::string& bookDir);

bool indexNativeChapterImages(const std::string& bookDir, uint32_t chapter, uint8_t* buffer, size_t bufferSize);
Error packageBook(const WeReadStore::BookRecord& book, const std::string& bookDir, const std::string& tocPath,
                  uint32_t chapterCount, uint8_t* buffer, size_t bufferSize, const std::string& finalPartPath,
                  WeReadStore::WorkCallback callback, void* callbackContext);

}  // namespace WeReadClient
