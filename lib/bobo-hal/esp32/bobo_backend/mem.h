// bobo-hal ESP32 backend for <bobo/mem.h>: the heap_caps_* calls themselves, always inlined.
// Included at the end of <bobo/mem.h>; do not include directly.
#pragma once

namespace bobo::mem {

// BoBoLite (BOBO_LITE: ESP32-S3 boards without usable PSRAM, the E39P1): a buffer
// asked for in PSRAM is served from internal RAM, so the many "keep this out of
// internal RAM" placements still work, just without the relief. The queries below
// are untouched: free_size / largest_free_block (Psram) still say there is no
// PSRAM, so code that needs megabytes (apps, big caches) keeps refusing.
#if defined(BOBO_LITE) && BOBO_LITE
BOBO_INLINE uint32_t lite_caps(uint32_t caps) {
  return (caps & MALLOC_CAP_SPIRAM) ? ((caps & ~MALLOC_CAP_SPIRAM) | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : caps;
}
#else
BOBO_INLINE uint32_t lite_caps(uint32_t caps) { return caps; }
#endif

BOBO_INLINE void* alloc(size_t bytes, uint32_t caps) { return heap_caps_malloc(bytes, lite_caps(caps)); }
BOBO_INLINE void* calloc(size_t count, size_t size, uint32_t caps) {
  return heap_caps_calloc(count, size, lite_caps(caps));
}
BOBO_INLINE void* realloc(void* ptr, size_t bytes, uint32_t caps) {
  return heap_caps_realloc(ptr, bytes, lite_caps(caps));
}
BOBO_INLINE void* alloc_aligned(size_t alignment, size_t bytes, uint32_t caps) {
  return heap_caps_aligned_alloc(alignment, bytes, lite_caps(caps));
}
BOBO_INLINE void* alloc_prefer(size_t bytes, uint32_t first, uint32_t second) {
  return heap_caps_malloc_prefer(bytes, 2, lite_caps(first), lite_caps(second));
}
BOBO_INLINE void* calloc_prefer(size_t count, size_t size, uint32_t first, uint32_t second) {
  return heap_caps_calloc_prefer(count, size, 2, lite_caps(first), lite_caps(second));
}
BOBO_INLINE void* realloc_prefer(void* ptr, size_t bytes, uint32_t first, uint32_t second) {
  return heap_caps_realloc_prefer(ptr, bytes, 2, lite_caps(first), lite_caps(second));
}
BOBO_INLINE void free(void* ptr) { heap_caps_free(ptr); }

BOBO_INLINE size_t free_size(uint32_t caps) { return heap_caps_get_free_size(caps); }
BOBO_INLINE size_t largest_free_block(uint32_t caps) { return heap_caps_get_largest_free_block(caps); }
BOBO_INLINE size_t min_free_size(uint32_t caps) { return heap_caps_get_minimum_free_size(caps); }
BOBO_INLINE size_t total_size(uint32_t caps) { return heap_caps_get_total_size(caps); }

BOBO_INLINE HeapStats stats(uint32_t caps) {
  HeapStats s;
  s.total = heap_caps_get_total_size(caps);
  s.free = heap_caps_get_free_size(caps);
  s.largest = heap_caps_get_largest_free_block(caps);
  s.minFree = heap_caps_get_minimum_free_size(caps);
  return s;
}

}  // namespace bobo::mem

// Compile-time proof that the flags are the native MALLOC_CAP_* bits (no code or data is emitted). Kept in
// this header, not in a .cpp: a library with no sources adds nothing to the link, so the link order and
// the code layout stay exactly as without bobo-hal.
static_assert(bobo::mem::Internal == MALLOC_CAP_INTERNAL, "bobo::mem::Internal must be MALLOC_CAP_INTERNAL");
static_assert(bobo::mem::Psram == MALLOC_CAP_SPIRAM, "bobo::mem::Psram must be MALLOC_CAP_SPIRAM");
static_assert(bobo::mem::Dma == MALLOC_CAP_DMA, "bobo::mem::Dma must be MALLOC_CAP_DMA");
#ifdef MALLOC_CAP_EXEC
static_assert(bobo::mem::Exec == MALLOC_CAP_EXEC, "bobo::mem::Exec must be MALLOC_CAP_EXEC");
#else
static_assert(bobo::mem::Exec == static_cast<uint32_t>(MALLOC_CAP_INVALID), "no executable heap: Exec must fail");
#endif
static_assert(bobo::mem::Byte == MALLOC_CAP_8BIT, "bobo::mem::Byte must be MALLOC_CAP_8BIT");
static_assert(bobo::mem::Word == MALLOC_CAP_32BIT, "bobo::mem::Word must be MALLOC_CAP_32BIT");
static_assert(bobo::mem::Default == MALLOC_CAP_DEFAULT, "bobo::mem::Default must be MALLOC_CAP_DEFAULT");
static_assert((bobo::mem::Psram | bobo::mem::Byte) == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT), "caps combine as bits");
