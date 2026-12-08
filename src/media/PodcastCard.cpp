#include "PodcastCard.h"

#include <CryptoPsa.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <SdPaths.h>
#include <bobo/mem.h>

#include <cstring>

#include "network/BoBoCloud.h"

namespace media::podcast {
namespace {
class External final : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t n) override { return bobo::mem::alloc(n, bobo::mem::Byte | bobo::mem::Psram); }
  void* reallocate(void* p, size_t n) override { return bobo::mem::realloc(p, n, bobo::mem::Byte | bobo::mem::Psram); }
  void deallocate(void* p) override { bobo::mem::free(p); }
};
constexpr size_t kHeader = crypto::SHA256_SIZE * 2, kMaxWire = kHeader + kStateBytes;
bool hexDigest(const void* data, size_t n, char (&out)[kHeader + 1]) {
  uint8_t digest[crypto::SHA256_SIZE];
  if (!crypto::sha256(data, n, digest)) return false;
  constexpr char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(digest); ++i) {
    out[2 * i] = hex[digest[i] >> 4];
    out[2 * i + 1] = hex[digest[i] & 15];
  }
  out[kHeader] = 0;
  return true;
}
}  // namespace
ArduinoJson::Allocator* externalJson() {
  static External allocator;
  return &allocator;
}
std::string currentScope() {
  const auto key = bobocloud::accountKey();
  if (key.compare(0, 3, "id:") || key.size() == 3) return {};  // never share a guest or mutable username store
  char digest[kHeader + 1];
  return hexDigest(key.data(), key.size(), digest) ? digest : "";
}
CardSlots::CardSlots(const std::string& scope) {
  if (scope.size() == kHeader && scope.find_first_not_of("0123456789abcdef") == std::string::npos)
    base_ = std::string(sdpaths::kDataDir) + "/podcast-" + scope;
}
Read CardSlots::read(unsigned slot, JsonDocument& doc) {
  if (base_.empty() || slot > 1 || !bobo::storage::exists(sdpaths::kDataDir)) return Read::Error;
  const auto path = base_ + (slot ? ".b" : ".a");
  if (!bobo::storage::exists(path.c_str())) return Read::Missing;
  // Whole-file HAL calls close the handle inside StorageLock. Even a forced
  // power-off which skips Activity cleanup cannot unmount under an open file.
  auto data = HalMemory::allocatePsram(kMaxWire + 2);
  if (!data) return Read::Error;
  auto* p = reinterpret_cast<char*>(data.get());
  const size_t n = bobo::storage::readFileToBuffer(path.c_str(), p, kMaxWire + 2);
  char check[kHeader + 1];
  if (n <= kHeader || n > kMaxWire || !hexDigest(p + kHeader, n - kHeader, check) || memcmp(check, p, kHeader))
    return Read::Error;
  return deserializeJson(doc, static_cast<const char*>(p) + kHeader, n - kHeader,
                         DeserializationOption::NestingLimit(3))
             ? Read::Error
             : Read::Ok;
}
bool CardSlots::replace(unsigned slot, const JsonDocument& doc) {
  const size_t n = measureJson(doc);
  if (base_.empty() || slot > 1 || !n || n > kStateBytes) return false;
  const size_t len = kHeader + n;
  auto data = HalMemory::allocatePsram(len + 2);
  if (!data) return false;
  char digest[kHeader + 1];
  auto* p = reinterpret_cast<char*>(data.get());
  if (serializeJson(doc, p + kHeader, n) != n || !hexDigest(p + kHeader, n, digest)) return false;
  memcpy(p, digest, kHeader);
  String wire;
  if (!wire.reserve(len) || !wire.concat(p, len)) return false;
  const auto tmp = base_ + ".tmp", dest = base_ + (slot ? ".b" : ".a");
  // Verify the flushed candidate before replacing the inactive slot. Never
  // recover from .tmp; the last committed slot remains authoritative on error.
  return bobo::storage::writeFile(tmp.c_str(), wire) && bobo::storage::readFileToBuffer(tmp.c_str(), p, len + 2) == len &&
         !memcmp(p, wire.c_str(), len) && bobo::storage::replaceFile(tmp.c_str(), dest.c_str());
}
}  // namespace media::podcast
