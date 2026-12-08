#pragma once

#include "LocalDecoder.h"
#include "LocalPlayback.h"

#include <bobo/storage_fwd.h>
namespace bobo::audio::playback {
void* psram(size_t bytes);
struct FileStamp {
  uint64_t size;
  uint32_t mtime, edges;
  bool operator==(const FileStamp& rhs) const { return size == rhs.size && mtime == rhs.mtime && edges == rhs.edges; }
};
struct Grant {
  MediaRef id;
  OwnerId owner;
  FileStamp stamp;
  Anchor anchor{};
  uint32_t duration = 0;
  const char* path() const { return reinterpret_cast<const char*>(this + 1); }
};
// The executor owns this table. Records never move, IDs never wrap or recycle. A trusted exact-path
// user grant is required; size, mtime and edge stamp additionally catch ordinary replacement/edit.
class LocalMediaCatalog final : public PlaybackCatalog {
 public:
  ~LocalMediaCatalog();
  struct Presented {
    uint64_t size;
    uint32_t mtime;
  };
  Result add(OwnerId owner, std::string_view path, MediaRef& ref, const Presented* expected = nullptr);
  Result resolve(OwnerId owner, MediaRef ref, PlaybackMedia& media) override;
  // Executor-scoped, borrowed only over the trusted station's service.play(). Never cached for resume.
  const PlaybackMedia* openingStation = nullptr;
  Grant* find(MediaRef ref) const;
  Result openChecked(const Grant& grant, bobo::storage::File& file) const;
  void invalidate(OwnerId owner);
  void collect();

 private:
  Grant** entries_ = nullptr;
  size_t count_ = 0, capacity_ = 0;
  uint32_t serial_ = 0;
};
}  // namespace bobo::audio::playback
