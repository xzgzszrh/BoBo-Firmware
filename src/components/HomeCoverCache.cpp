#include "HomeCoverCache.h"

#include <GfxRenderer.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <string>

#include <algorithm>
#include <functional>

#include "UITheme.h"

namespace fui = freeink::ui;

void HomeCoverCache::begin() {
  // Cover regions do not overlap. Each may widen by one physical byte per row.
  coverCacheCapacity = renderer.getRegionByteSize(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight()) +
                       MAX_COVERS * std::max(renderer.getScreenWidth(), renderer.getScreenHeight());
  coverCache = HalMemory::allocatePsram(coverCacheCapacity);
  if (!coverCache) {
    LOG_ERR("HOME", "PSRAM cover cache unavailable (%u bytes); rendering uncached", unsigned(coverCacheCapacity));
    coverCacheCapacity = 0;
  }
}

void HomeCoverCache::invalidate() {
  coverCacheUsed = 0;
  cachedCovers.fill(CachedCover{});
}

void HomeCoverCache::invalidate(size_t index) {
  if (index < cachedCovers.size()) cachedCovers[index].valid = false;
}

void HomeCoverCache::prepare() {
  const int orientation = static_cast<int>(renderer.getOrientation());
  if (coverCacheOrientation != orientation || coverCachePolarity != SETTINGS.screenInverted) {
    coverCachePolarity = SETTINGS.screenInverted;
    invalidate();
    coverCacheOrientation = orientation;
  }
}

bool HomeCoverCache::paint(fui::Rect rect, size_t index, const std::string& path, bool fillSlot, bool spine, bool frame,
                           bool placeholder) {
  if (index >= cachedCovers.size()) return false;
  auto& cached = cachedCovers[index];
  const size_t sourceHash = std::hash<std::string>{}(path);
  if (cached.sourceHash != sourceHash || cached.fillSlot != fillSlot || cached.spine != spine ||
      cached.frame != frame)
    cached.valid = false;
  cached.frame = frame;
  cached.sourceHash = sourceHash;
  cached.fillSlot = fillSlot;
  cached.spine = spine;
  if (cached.valid && !cached.sourceReady && !path.empty() && bobo::storage::exists(path.c_str())) cached.valid = false;
  uint8_t* const cacheData = coverCache.get();
  if (coverCache && cached.valid && cached.rect.x == rect.x && cached.rect.y == rect.y &&
      cached.rect.width == rect.width && cached.rect.height == rect.height &&
      renderer.copyBufferToRegion(rect.x, rect.y, rect.width, rect.height, cacheData + cached.offset, cached.bytes)) {
    return true;
  }
  cached.valid = false;
  cached.artwork = rect;
  bool drawn = false;
  if (!path.empty() && bobo::storage::openFileForRead("HOME", path, coverFile)) {
    if (coverBitmap.parseHeaders() == BmpReaderError::Ok && coverBitmap.getWidth() > 0 && coverBitmap.getHeight() > 0) {
      LOG_DBG("HOME", "Cover %u: %s %dx%d %u-bit", unsigned(index), path.c_str(), coverBitmap.getWidth(),
              coverBitmap.getHeight(), coverBitmap.getBpp());
      // The art nudges a few px right of center; the spine below hugs its
      // left edge either way.
      constexpr int ART_SHIFT = 3;
      if (fillSlot) {
        drawn = GUI.drawCoverThumbFill(renderer, coverBitmap, Rect{rect.x, rect.y, rect.width, rect.height}, ART_SHIFT);
      } else {
        const float scale = std::min({1.0f, static_cast<float>(rect.width) / coverBitmap.getWidth(),
                                      static_cast<float>(rect.height) / coverBitmap.getHeight()});
        cached.artwork = {
            static_cast<int16_t>(rect.x + (rect.width - static_cast<int>(coverBitmap.getWidth() * scale)) / 2),
            static_cast<int16_t>(rect.y + (rect.height - static_cast<int>(coverBitmap.getHeight() * scale)) / 2),
            static_cast<int16_t>(coverBitmap.getWidth() * scale),
            static_cast<int16_t>(coverBitmap.getHeight() * scale)};
        drawn = renderer.drawBitmap(
            coverBitmap, rect.x + (rect.width - static_cast<int>(coverBitmap.getWidth() * scale)) / 2,
            rect.y + (rect.height - static_cast<int>(coverBitmap.getHeight() * scale)) / 2, rect.width, rect.height);
      }
      if (drawn && fillSlot && frame) {
        renderer.drawRect(rect.x, rect.y, rect.width, rect.height);
        if (spine) {
          renderer.fillRect(rect.x, rect.y, 3, rect.height);
          renderer.fillRectDither(rect.x + 3, rect.y, 2, rect.height, Color::LightGray);
        }
      }
    }
    coverFile.close();
  }
  cached.sourceReady = drawn;
  if (!drawn && !placeholder) {
    cached.valid = false;
    return false;  // the caller draws its own no-art cover
  }
  if (!drawn) {
    GUI.drawCoverPlaceholder(renderer, Rect{rect.x, rect.y, rect.width, rect.height});
    renderer.drawRect(rect.x, rect.y, rect.width, rect.height);
  }
  if (coverCache) {
    const size_t needed = renderer.getRegionByteSize(rect.x, rect.y, rect.width, rect.height);
    if (needed > cached.bytes && needed <= coverCacheCapacity - coverCacheUsed) {
      cached.offset = coverCacheUsed;
      cached.bytes = needed;
      coverCacheUsed += needed;
    }
    if (needed > 0 && needed <= cached.bytes) {
      cached.rect = rect;
      cached.valid =
          renderer.copyRegionToBuffer(rect.x, rect.y, rect.width, rect.height, cacheData + cached.offset, cached.bytes);
    }
  }
  return true;  // The cover slot is painted, including fallback art.
}
