#pragma once

#include <cstddef>

class GfxRenderer;

// Frees memory that can be rebuilt later, for screens that need a lot of PSRAM
// at once (native apps). Cheapest first: font glyph caches and the image render
// cache, then the reader's font files, which the next book open reloads.
namespace MemoryReclaim {

// Make PSRAM hold one free block of at least `largestBlock` bytes and
// `totalFree` bytes overall. Returns whether that holds afterwards.
// Main task only; takes the RenderLock.
bool ensurePsram(GfxRenderer& renderer, size_t largestBlock, size_t totalFree, const char* reason);

}  // namespace MemoryReclaim
