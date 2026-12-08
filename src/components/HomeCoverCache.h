#pragma once

#include <Bitmap.h>
#include <FreeInkUICore.h>
#include <HalMemory.h>
#include <bobo/storage.h>

#include <array>
#include <string>

class GfxRenderer;

// Screen-lifetime thumbnail decoding and PSRAM region snapshots.
class HomeCoverCache {
 public:
  static constexpr size_t MAX_COVERS = 12;
  explicit HomeCoverCache(GfxRenderer& renderer) : renderer(renderer) {}
  void begin();
  void prepare();
  void invalidate();
  void invalidate(size_t index);
  freeink::ui::Rect artworkRect(size_t index) const {
    return index < cachedCovers.size() ? cachedCovers[index].artwork : freeink::ui::Rect{};
  }
  // fillSlot: enlarge / crop the art to the slot, framed (unless `frame` is
  // false: BoBo阅读's flat covers), with the false spine at its left edge
  // unless `spine` is false. Without art the default cover is painted, or
  // nothing at all (returns false) when `placeholder` is false.
  bool paint(freeink::ui::Rect rect, size_t index, const std::string& path, bool fillSlot = true, bool spine = true,
             bool frame = true, bool placeholder = true);

 private:
  struct CachedCover {
    freeink::ui::Rect rect{};
    freeink::ui::Rect artwork{};
    size_t offset = 0;
    size_t bytes = 0;
    size_t sourceHash = 0;
    bool fillSlot = true;
    bool spine = true;
    bool frame = true;
    bool valid = false;
    bool sourceReady = false;
  };
  HalMemory::PsramBuffer coverCache;
  std::array<CachedCover, MAX_COVERS> cachedCovers{};
  size_t coverCacheCapacity = 0;
  size_t coverCacheUsed = 0;
  int coverCacheOrientation = -1;
  int coverCachePolarity = -1;

  bobo::storage::File coverFile;
  Bitmap coverBitmap{coverFile};
  GfxRenderer& renderer;
};
