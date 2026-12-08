#include "CatalogCard.h"

#include <HalMemory.h>
#include <bobo/storage.h>
#include <SdPaths.h>
#include <bobo/mem.h>

#include <atomic>
#include <cstring>
#include <mutex>

namespace media::catalog {
namespace {
// No fallback into internal RAM under pressure; keep the last complete snapshot on OOM.
class External final : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t n) override { return bobo::mem::alloc(n, bobo::mem::Psram | bobo::mem::Byte); }
  void* reallocate(void* p, size_t n) override { return bobo::mem::realloc(p, n, bobo::mem::Psram | bobo::mem::Byte); }
  void deallocate(void* p) override { bobo::mem::free(p); }
};
External external;
std::atomic<bool> interested{false};
std::mutex io, publication;
bool stopped = false;

uint32_t sum(const uint8_t* p, size_t n) {
  uint32_t h = 2166136261u; // Tear detection, not authority for the contents of a removable card.
  while (n--) h = (h ^ *p++) * 16777619u;
  return h;
}
uint32_t word(const uint8_t* p) {
  return p[0] | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
void encode(uint8_t* p, uint32_t n) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(n >> (8*i)); }
using Header = uint8_t[24];
Read header(bobo::storage::File& f, Header& h) {
  const auto size = f.fileSize64();
  if (size < sizeof h) return Read::Torn;
  if (f.read(h, sizeof h) != sizeof h) return Read::Error;
  return !memcmp(h, "BMC1", 4) && word(h+4) && word(h+8) <= 1 && word(h+12) && word(h+12) <= kMaxBytes &&
         size == sizeof h + word(h+12) && word(h+20) == sum(h, 20) ? Read::Ok : Read::Torn;
}
class Card final : public Store {
 public:
  bool inspect(int i, Slot& slot) override {
    std::lock_guard<std::mutex> guard(io);
    slot = {};
    if (stopped || !bobo::storage::ready()) return false;
    if (!bobo::storage::exists(sdpaths::kPublicMediaSlots[i])) return true;
    bobo::storage::File f;
    Header h;
    if (!bobo::storage::openFileForRead("MEDIA", sdpaths::kPublicMediaSlots[i], f)) return false;
    const auto r = header(f, h);
    if (r != Read::Ok) return r == Read::Torn;
    slot = {word(h+4), word(h+8) != 0};
    return true;
  }
  Read load(int i, JsonDocument& d) override {
    std::lock_guard<std::mutex> guard(io);
    bobo::storage::File f;
    Header h;
    if (stopped || !bobo::storage::openFileForRead("MEDIA", sdpaths::kPublicMediaSlots[i], f)) return Read::Error;
    const auto r = header(f, h);
    if (r != Read::Ok) return r;
    const auto n = word(h+12);
    auto p = HalMemory::allocatePsram(n);
    if (!p || f.read(p.get(), n) != int(n)) return Read::Error;
    if (word(h+16) != sum(p.get(), n)) return Read::Torn;
    const auto e = deserializeJson(d, static_cast<const uint8_t*>(p.get()), n, DeserializationOption::NestingLimit(5));
    return !e ? Read::Ok : e == DeserializationError::NoMemory ? Read::Error : Read::Torn;
  }
  bool write(int i, Slot slot, const JsonDocument& d) override {
    const size_t n = measureJson(d);
    if (!n || n > kMaxBytes) return false;
    auto p = HalMemory::allocatePsram(n);
    if (!p || serializeJson(d, p.get(), n) != n) return false;
    Header h{'B','M','C','1'};
    encode(h+4, slot.generation); encode(h+8, slot.complete); encode(h+12, n);
    encode(h+16, sum(p.get(), n)); encode(h+20, sum(h, 20));
    std::lock_guard<std::mutex> visible(publication);
    std::lock_guard<std::mutex> guard(io);
    if (stopped || !bobo::storage::ready()) return false;
    const auto tmp = sdpaths::kPublicMediaTemp, dst = sdpaths::kPublicMediaSlots[i];
    {
      bobo::storage::File f;
      if (!bobo::storage::openFileForWrite("MEDIA", tmp, f) || f.write(h,sizeof h) != sizeof h || f.write(p.get(),n) != n)
        return false;
    }
    {
      bobo::storage::File f;
      Header verify;
      if (!bobo::storage::openFileForRead("MEDIA", tmp, f) || header(f, verify) != Read::Ok || memcmp(h, verify, sizeof h) ||
          f.read(p.get(), n) != int(n) || sum(p.get(), n) != word(h+16)) return false;
    }
    // The input slot and the last browsable slot are both untouched even if the rename fails.
    return (!bobo::storage::exists(dst) || bobo::storage::remove(dst)) && bobo::storage::rename(tmp, dst);
  }
};
Card card;
}  // namespace
bool loadLocal(JsonDocument& published) {
  interested.store(true);
  std::lock_guard<std::mutex> visible(publication);
  return latest(card, published);
}
void refreshInWindow(Fetch fetch) {
  if (interested.load()) advance(card, fetch, &external);
}
void stopCardUse() {
  std::lock_guard<std::mutex> guard(io);
  stopped = true;
}
}  // namespace media::catalog
