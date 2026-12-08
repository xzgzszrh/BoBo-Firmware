#pragma once
// Faults below the production transaction boundary (card, NVS, clock, Wi-Fi, account authority).
#include "../s4_radio/platform.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <utility>

#define BOBO_SD_DATA_DIR "/.bobo"
namespace fake {
struct Node { std::string bytes; bool dir = false; uint64_t reported = UINT64_MAX; };
using Nodes = std::map<std::string, std::shared_ptr<Node>>;
inline Nodes disk;
inline std::map<std::string, std::string> nvs;
inline std::string pending, pendingKey, owner = "A";
inline uint32_t generation = 1;
inline int resolveCalls = 0, wifiCalls = 0, cardCalls = 0, opens = 0, closes = 0;
inline bool confirmed = true, online = true, noFlash = false, commitFault = false, ambiguousCommit = false;
inline bool shortWrite = false, badClose = false, badFlush = false, shortRead = false, renameFault = false;
inline uint64_t free = 1ull << 32;
inline std::function<void()> onRead, onCreate, onWrite, onTick;
inline void put(std::string path, std::string bytes) {
  disk[std::move(path)] = std::make_shared<Node>(Node{std::move(bytes)});
}
}  // namespace fake

constexpr unsigned O_RDONLY = 0, O_WRONLY = 1, O_CREAT = 2, O_EXCL = 4;
struct HalFile {
  std::shared_ptr<fake::Node> node;
  size_t pos = 0;
  bool writing = false;
  HalFile() = default;
  explicit HalFile(std::shared_ptr<fake::Node> n, bool w) : node(std::move(n)), writing(w) { ++fake::opens; }
  HalFile(HalFile&&) = default;
  HalFile& operator=(HalFile&& f) noexcept {
    if (node) close();
    node = std::move(f.node); pos = f.pos; writing = f.writing;
    return *this;
  }
  ~HalFile() { if (node) close(); }
  explicit operator bool() const { return bool(node); }
  bool isDirectory() const { return node->dir; }
  uint64_t fileSize64() const { return node->reported == UINT64_MAX ? node->bytes.size() : node->reported; }
  bool seekSet(size_t p) { pos = p; return pos <= node->bytes.size(); }
  int read(void* dst, size_t n) {
    if (fake::onRead) fake::onRead();
    if (fake::shortRead) return -1;
    n = std::min(n, node->bytes.size() - pos);
    memcpy(dst, node->bytes.data() + pos, n); pos += n;
    return int(n);
  }
  size_t write(const uint8_t* p, size_t n) {
    assert(writing);
    if (fake::onWrite) fake::onWrite();
    if (fake::shortWrite) n /= 2;
    node->bytes.append(reinterpret_cast<const char*>(p), n);
    return n;
  }
  bool rename(const char* dest) {
    if (!node || fake::renameFault || fake::disk.count(dest)) return false;
    auto it = std::find_if(fake::disk.begin(), fake::disk.end(), [&](const auto& item) { return item.second == node; });
    if (it == fake::disk.end()) return false;
    fake::disk.erase(it); fake::disk[dest] = node; return true;
  }
  bool close() {
    if (writing && fake::badFlush && !node->bytes.empty()) node->bytes[0] ^= 4;
    node.reset(); ++fake::closes;
    return !(writing && fake::badClose);
  }
};
inline struct Card {
  bool ready() { ++fake::cardCalls; return true; }
  bool ensureDirectoryExists(const char* p) { return std::string(p) == "/.bobo/episodes"; }
  bool exists(const char* p) { ++fake::cardCalls; return fake::disk.count(p); }
  uint64_t freeBytes() { return fake::free; }
  HalFile open(const char* p, unsigned mode) {
    ++fake::cardCalls;
    auto it = fake::disk.find(p);
    if (mode == O_RDONLY) return it == fake::disk.end() ? HalFile{} : HalFile(it->second, false);
    assert(mode == (O_CREAT | O_EXCL | O_WRONLY));
    if (it != fake::disk.end()) return {};
    fake::put(p, {});
    if (fake::onCreate) fake::onCreate();
    return HalFile(fake::disk[p], true);
  }
  bool remove(const char* p) { assert(std::string(p).substr(strlen(p)-5) == ".part"); return fake::disk.erase(p); }
  bool rename(const char* a, const char* b) {
    if (fake::renameFault || exists(b) || !exists(a)) return false;
    fake::disk[b] = fake::disk[a]; fake::disk.erase(a); return true;
  }
} Storage;

// The NVS faults, as the bobo-hal key-value store EpisodeCache uses since bobo-hal (<bobo/kv.h>; on the
// device these are the nvs_* calls themselves).
#include <bobo/kv.h>
namespace bobo::storage::kv {
inline Err open(const char* ns, Mode, Handle* h) {
  assert(!strcmp(ns, "bobo")); *h = 1; return kOk;
}
inline void close(Handle) { fake::pending.clear(); }
inline Err get_blob(Handle, const char* key, void* dst, size_t* n) {
  auto it = fake::nvs.find(key);
  if (it == fake::nvs.end()) return kNotFound;
  if (it->second.size() > *n) return -3;
  *n = it->second.size(); memcpy(dst, it->second.data(), *n); return kOk;
}
inline Err set_blob(Handle, const char* key, const void* src, size_t n) {
  if (fake::noFlash) return kNoSpace;
  fake::pending.assign(static_cast<const char*>(src), n); fake::pendingKey = key; return kOk;
}
inline Err commit(Handle) {
  if (!fake::commitFault || fake::ambiguousCommit) fake::nvs[fake::pendingKey] = fake::pending;
  return fake::commitFault ? -3 : kOk;
}
}  // namespace bobo::storage::kv

extern "C" {
void* EVP_MD_CTX_new();
void EVP_MD_CTX_free(void*);
const void* EVP_sha256();
int EVP_DigestInit_ex(void*, const void*, void*);
int EVP_DigestUpdate(void*, const void*, size_t);
int EVP_DigestFinal_ex(void*, unsigned char*, unsigned*);
}
namespace crypto {
struct Sha256 {
  void* ctx = EVP_MD_CTX_new();
  Sha256() { assert(ctx && EVP_DigestInit_ex(ctx, EVP_sha256(), nullptr)); }
  ~Sha256() { EVP_MD_CTX_free(ctx); }
  bool update(const void* p, size_t n) { return EVP_DigestUpdate(ctx, p, n); }
  bool finish(uint8_t* out) { unsigned n; return EVP_DigestFinal_ex(ctx, out, &n) && n == 32; }
};
}  // namespace crypto
#include "media/ResolvedSource.h"
namespace bobocloud {
bobo::svc::Result requestMediaSource(const std::string&, uint32_t, media::sources::detail::Destination);
inline uint32_t accountGeneration() { return fake::generation; }
inline std::string accountKey() { return fake::owner.empty() ? "" : "id:" + fake::owner; }
struct Status { bool registered, bound, lastCheckinOk; std::string ownerId; };
inline Status status() { return {true, !fake::owner.empty(), fake::confirmed, fake::owner}; }
}  // namespace bobocloud
namespace NetworkStartup {
struct WifiLease {
  WifiLease(bool, bool) { ++fake::wifiCalls; }
  bool wait(uint32_t, const std::atomic<bool>*) { return fake::online; }
};
}  // namespace NetworkStartup
inline void vTaskDelay(unsigned) { ++sim::p.ms; if (fake::onTick) fake::onTick(); }
// EpisodeDownload's yield since bobo-hal (bobo::os::sleep_ticks), on the same simulated clock.
#include <bobo/os.h>
namespace bobo::os {
inline void sleep_ticks(Ticks ticks) { vTaskDelay(ticks); }
}  // namespace bobo::os
