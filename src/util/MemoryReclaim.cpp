#include "MemoryReclaim.h"

#include <Epub/blocks/ImageBlock.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <bobo/log.h>
#include <cstddef>
#include <bobo/mem.h>

#include "SdCardFontSystem.h"
#include "activities/RenderLock.h"

namespace MemoryReclaim {

namespace {

size_t psramLargest() { return bobo::mem::largest_free_block(bobo::mem::Psram); }
size_t psramFree() { return bobo::mem::free_size(bobo::mem::Psram); }

bool fits(const size_t largestBlock, const size_t totalFree) {
  return psramLargest() >= largestBlock && psramFree() >= totalFree;
}

}  // namespace

bool ensurePsram(GfxRenderer& renderer, const size_t largestBlock, const size_t totalFree, const char* reason) {
  if (fits(largestBlock, totalFree)) return true;
  LOG_INF("MEM", "reclaim for %s: PSRAM free %u largest %u, want %u / %u", reason,
          static_cast<unsigned>(psramFree()), static_cast<unsigned>(psramLargest()),
          static_cast<unsigned>(totalFree), static_cast<unsigned>(largestBlock));
  RenderLock lock;
  // Caches that fault back in on demand.
  if (auto* fontCache = renderer.getFontCacheManager()) fontCache->releaseSdFontCaches();
  ImageBlock::releaseRenderCache();
  // The reader's font files (resident bytes, prefix caches, FreeType faces):
  // ReaderActivity's ensureLoaded() loads them again on the next book open.
  if (!fits(largestBlock, totalFree)) sdFontSystem.releaseReaderFont(renderer);
  const bool ok = fits(largestBlock, totalFree);
  LOG_INF("MEM", "reclaim for %s: PSRAM free %u largest %u%s", reason, static_cast<unsigned>(psramFree()),
          static_cast<unsigned>(psramLargest()), ok ? "" : " (still short)");
  return ok;
}

}  // namespace MemoryReclaim
