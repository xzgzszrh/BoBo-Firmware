#include "SyncSdStore.h"

#include <bobo/storage.h>
#include <SdPaths.h>
#include <stdio.h>
#include <string.h>

namespace bobosync {
namespace {
constexpr size_t SlotSize = 4 + 8 + JournalMetaBytes + 4;
constexpr const char* Slot[] = {"meta0.bin", "meta1.bin"};
constexpr const char* Queue = "queue.bin";

bool ownerId(const char* p) {
  if (!p || strlen(p) != 36) return false;
  for (unsigned i = 0; i < 36; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (p[i] != '-') return false;
    } else if (!(p[i] >= '0' && p[i] <= '9') && !(p[i] >= 'a' && p[i] <= 'f')) return false;
  }
  return true;
}

template <size_t N>
bool join(char (&out)[N], const char* parent, const char* name) {
  const int n = snprintf(out, N, "%s/%s", parent, name);
  return n > 0 && static_cast<size_t>(n) < N;
}

uint32_t checksum(const uint8_t* p, size_t n) {
  uint32_t c = UINT32_MAX;
  while (n--) {
    c ^= *p++;
    for (unsigned i = 0; i < 8; ++i) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
  }
  return ~c;
}
void encode(uint8_t* p, uint64_t x, size_t bytes) {
  for (size_t i = 0; i < bytes; ++i, x >>= 8) p[i] = static_cast<uint8_t>(x);
}
uint64_t decode(const uint8_t* p, size_t bytes) {
  uint64_t x = 0;
  while (bytes) x = (x << 8) | p[--bytes];
  return x;
}

bool createFile(const char* dir, const char* name, const uint8_t* bytes, size_t n) {
  char path[96];
  if (!join(path, dir, name)) return false;
  auto f = bobo::storage::open(path, O_CREAT | O_EXCL | O_RDWR);
  if (!f) return false;
  const bool ok = !f.isDirectory() && (!n || f.write(bytes, n) == n);
  return f.close() && ok;
}

Result inspectSlot(const char* dir, unsigned index, uint64_t& generation, uint8_t* bytes) {
  char path[96];
  if (!join(path, dir, Slot[index])) return Result::Invalid;
  auto f = bobo::storage::open(path, O_RDONLY);
  if (!f) return Result::Io;  // never hide an unreadable sibling by using an older generation
  const bool shape = !f.isDirectory() && f.fileSize64() == SlotSize;
  const bool read = shape && f.read(bytes, SlotSize) == static_cast<int>(SlotSize);
  if (!f.close()) return Result::Io;
  if (!shape) return Result::Corrupt;
  if (!read) return Result::Io;
  generation = 0;
  if (memcmp(bytes, "BSM2", 4) || decode(bytes + SlotSize - 4, 4) != checksum(bytes, SlotSize - 4))
    return Result::Ok;  // unused or torn slot; only the other complete slot can be selected
  generation = decode(bytes + 4, 8);
  return generation ? Result::Ok : Result::Corrupt;
}

bool writeSlot(const char* dir, unsigned index, const uint8_t* bytes) {
  char path[96];
  if (!join(path, dir, Slot[index])) return false;
  auto f = bobo::storage::open(path, O_RDWR);
  if (!f) return false;
  const bool ok = !f.isDirectory() && f.fileSize64() == SlotSize && f.write(bytes, SlotSize) == SlotSize;
  return f.close() && ok;
}
}  // namespace

Result SdStore::open(const char* owner, void* meta, size_t size) {
  dir_[0] = 0;
  generation_ = 0;
  if (!ownerId(owner) || !meta || size != JournalMetaBytes) return Result::Invalid;
  if (!bobo::storage::ready()) return Result::Io;
  char parent[64], dir[sizeof(dir_)], path[96];
  if (!join(parent, sdpaths::kSyncDir, "v1") || !join(dir, parent, owner) || !join(path, dir, Queue))
    return Result::Invalid;
  if (!bobo::storage::ensureDirectoryExists(parent)) return Result::Io;
  if (!bobo::storage::exists(dir)) {
    // SdFat mkdir creates the final component exclusively (unlike ensureDirectoryExists).
    // An interrupted first creation leaves an inaccessible space for explicit repair, not an empty journal.
    const uint8_t blank[SlotSize] = {};
    if (!bobo::storage::mkdir(dir, false) || !createFile(dir, Queue, nullptr, 0) ||
        !createFile(dir, Slot[0], blank, SlotSize) || !createFile(dir, Slot[1], blank, SlotSize)) return Result::Io;
    strcpy(dir_, dir);
    return Result::Empty;
  }
  auto q = bobo::storage::open(path, O_RDONLY);
  if (!q) return Result::Io;
  const bool shape = !q.isDirectory() && q.fileSize64() <= QueueLimit;
  if (!q.close()) return Result::Io;
  if (!shape) return Result::Corrupt;
  uint64_t gen[2];
  uint8_t bytes[2][SlotSize];
  for (unsigned i = 0; i < 2; ++i) {
    const Result r = inspectSlot(dir, i, gen[i], bytes[i]);
    if (r != Result::Ok) return r;
  }
  const unsigned best = gen[1] > gen[0] ? 1 : 0, other = best ^ 1;
  if (!gen[best]) return Result::Corrupt;
  if (gen[best] == gen[other]) {
    if (memcmp(bytes[best], bytes[other], SlotSize)) return Result::Corrupt;
  } else {
    // Adjacent generations can coexist only between the two closes. A single
    // torn copy has gen=0. Restore redundancy before any dedup/ACK can succeed.
    if (gen[other] && gen[best] - gen[other] != 1) return Result::Corrupt;
    if (!writeSlot(dir, other, bytes[best])) return Result::Io;
  }
  generation_ = gen[best];
  memcpy(meta, bytes[best] + 12, JournalMetaBytes);
  strcpy(dir_, dir);
  return Result::Ok;
}

bool SdStore::readAt(uint32_t off, void* dst, size_t n) {
  char path[96];
  if (!dir_[0] || !bobo::storage::ready() || !dst || off > QueueLimit || n > QueueLimit - off || !join(path, dir_, Queue))
    return false;
  auto f = bobo::storage::open(path, O_RDONLY);
  if (!f) return false;
  const bool ok = !f.isDirectory() && f.seekSet(off) && f.read(dst, n) == static_cast<int>(n);
  return f.close() && ok;
}

bool SdStore::writeAt(uint32_t off, const void* src, size_t n) {
  char path[96];
  if (!dir_[0] || !bobo::storage::ready() || !src || off > QueueLimit || n > QueueLimit - off || !join(path, dir_, Queue))
    return false;
  auto f = bobo::storage::open(path, O_RDWR);  // no create, truncate or append on any recovery/update path
  if (!f) return false;
  const bool ok = !f.isDirectory() && f.seekSet(off) && f.write(src, n) == n;
  return f.close() && ok;
}

bool SdStore::flush() {
  // HalFile::flush is void. Each writeAt already checked SdFat close() (which calls sync()).
  return dir_[0] && bobo::storage::ready();
}

bool SdStore::replaceMeta(const void* meta, size_t size) {
  if (!dir_[0] || !bobo::storage::ready() || !meta || size != JournalMetaBytes || generation_ == UINT64_MAX) return false;
  uint8_t bytes[SlotSize];
  memcpy(bytes, "BSM2", 4);
  encode(bytes + 4, generation_ + 1, 8);
  memcpy(bytes + 12, meta, size);
  encode(bytes + SlotSize - 4, checksum(bytes, SlotSize - 4), 4);
  const unsigned first = static_cast<unsigned>(generation_ & 1);
  // A confirmed enqueue must survive losing EITHER metadata sector later, even
  // after the business layer has removed its original pending operation.
  if (!writeSlot(dir_, first, bytes) || !writeSlot(dir_, first ^ 1, bytes)) {
    dir_[0] = 0;  // ambiguous write/close; re-select the slot from disk before the next transaction
    return false;
  }
  ++generation_;
  return true;
}
}  // namespace bobosync
