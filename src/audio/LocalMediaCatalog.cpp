#include "LocalMediaCatalog.h"
#include "StationInput.h"

#include <bobo/storage.h>
#include <bobo/mem.h>

#include <algorithm>
#include <cstring>
#include <new>

namespace bobo::audio::playback {
namespace {
constexpr auto caps = bobo::mem::Psram | bobo::mem::Byte;
Result inspect(const char* path, bobo::storage::File& file, FileStamp& stamp) {
  file = bobo::storage::open(path, O_RDONLY);
  if (!file) return Result::NotFound;
  if (file.isDirectory()) return Result::Denied;
  char leaf[256]{};
  if (!file.getName(leaf, sizeof(leaf)) || strcmp(leaf, strrchr(path, '/') + 1)) return Result::Denied;
  stamp.size = file.fileSize64();
  stamp.mtime = file.modificationTime();
  stamp.edges = 2166136261u;
  if (!stamp.size) return Result::Invalid;
  uint8_t buf[256];
  const size_t n = std::min<uint64_t>(sizeof(buf), stamp.size);
  for (auto offset : {uint64_t(0), stamp.size - n}) {
    if (!file.seek64(offset) || file.read(buf, n) != int(n)) return Result::Io;
    for (size_t i = 0; i < n; ++i) stamp.edges = (stamp.edges ^ buf[i]) * 16777619u;
  }
  return Result::Ok;
}
}  // namespace
void* psram(size_t bytes) { return bobo::mem::alloc(bytes, caps); }
LocalMediaCatalog::~LocalMediaCatalog() {
  for (size_t i = 0; i < count_; ++i) bobo::mem::free(entries_[i]);
  bobo::mem::free(entries_);
}
Result LocalMediaCatalog::add(OwnerId owner, std::string_view path, MediaRef& ref, const Presented* expected) {
  ref = 0;
  if (!owner) return Result::Invalid;
  // Validate the same immutable bytes we pass to SdFat (also catches embedded NULs).
  char name[256]{};
  if (path.empty() || path.size() >= sizeof(name)) return Result::Denied;
  memcpy(name, path.data(), path.size());
  path = {name, path.size()};
  const Result valid = validatePlaybackMedia({MediaKind::Sd, path, {}});
  if (valid != Result::Ok) return valid;
  if (formatOf(path) == Format::Unsupported) return Result::Unsupported;
  if (count_ == PlaybackService::kMaxTracks || serial_ == INT32_MAX) return Result::NoSpace;
  bobo::storage::File file;
  FileStamp stamp{};
  const auto r = inspect(name, file, stamp);
  if (r != Result::Ok) return r;
  if (expected && (expected->size != stamp.size || expected->mtime != stamp.mtime)) return Result::NotFound;
  if (capacity_ == count_) {
    const size_t bigger = capacity_ ? capacity_ * 2 : 16;
    void* p = bobo::mem::realloc(entries_, bigger * sizeof(Grant*), caps);
    if (!p) return Result::NoSpace;
    entries_ = static_cast<Grant**>(p);
    capacity_ = bigger;
  }
  void* storage = psram(sizeof(Grant) + path.size() + 1);
  if (!storage) return Result::NoSpace;
  auto* grant = new (storage) Grant{++serial_, owner, stamp};
  memcpy(reinterpret_cast<char*>(grant + 1), name, path.size() + 1);
  entries_[count_++] = grant;
  ref = grant->id;
  return Result::Ok;
}
Grant* LocalMediaCatalog::find(MediaRef id) const {
  if (!count_ || !id) return nullptr;
  auto it = std::lower_bound(entries_, entries_ + count_, id, [](auto g, auto key) { return g->id < key; });
  return it != entries_ + count_ && (*it)->id == id && (*it)->owner ? *it : nullptr;
}
Result LocalMediaCatalog::resolve(OwnerId owner, MediaRef ref, PlaybackMedia& media) {
  if (ref == stationRef) {
    if (!openingStation || owner != stationOwner) return Result::Denied;
    media = *openingStation;
    return Result::Ok;
  }
  auto* grant = find(ref);
  if (!grant) return Result::NotFound;
  if (grant->owner != owner) return Result::Denied;
  media = {MediaKind::Sd, grant->path(), {}, ref};
  return Result::Ok;
}
Result LocalMediaCatalog::openChecked(const Grant& grant, bobo::storage::File& file) const {
  FileStamp now{};
  const auto r = inspect(grant.path(), file, now);
  return r == Result::Ok && !(now == grant.stamp) ? Result::Denied : r;
}
void LocalMediaCatalog::invalidate(OwnerId owner) {
  for (size_t i = 0; i < count_; ++i)
    if (entries_[i]->owner == owner) entries_[i]->owner = 0;
}
void LocalMediaCatalog::collect() {
  size_t keep = 0;
  for (size_t i = 0; i < count_; ++i) {
    if (entries_[i]->owner)
      entries_[keep++] = entries_[i];
    else
      bobo::mem::free(entries_[i]);
  }
  count_ = keep;
  if (!count_) {
    bobo::mem::free(entries_);
    entries_ = nullptr;
    capacity_ = 0;
  }
}
}  // namespace bobo::audio::playback
