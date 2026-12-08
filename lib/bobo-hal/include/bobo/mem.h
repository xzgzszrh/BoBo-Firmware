// bobo-hal: memory placement by capability, heap statistics.
//
// Capability flags are combined with |. Their values come from the backend (<bobo_backend/mem_types.h>):
// on ESP32 each flag IS the matching MALLOC_CAP_* bit, so a converted call passes exactly the same
// argument to heap_caps_* as before and nothing is translated at run time.
//   Internal  on-chip SRAM (fast, small)        Psram    external PSRAM (big buffers)
//   Dma       reachable by peripheral DMA        Exec     may hold executable code
//   Byte      byte-addressable (ESP32 MALLOC_CAP_8BIT; required for anything that is not 32-bit words)
//   Word      32-bit accessible only is enough   Default  the plain malloc() pool
// Every pointer from these functions is released with bobo::mem::free (on ESP32 plain free() is
// equivalent; existing code that calls free() on such memory stays correct).
#pragma once

#include <bobo/hal.h>

#include <cstddef>
#include <cstdint>

#include <bobo_backend/mem_types.h>

namespace bobo::mem {

enum Cap : uint32_t {
  Internal = BOBO_MEM_CAP_INTERNAL,
  Psram = BOBO_MEM_CAP_PSRAM,
  Dma = BOBO_MEM_CAP_DMA,
  Exec = BOBO_MEM_CAP_EXEC,
  Byte = BOBO_MEM_CAP_BYTE,
  Word = BOBO_MEM_CAP_WORD,
  Default = BOBO_MEM_CAP_DEFAULT,
};

BOBO_INLINE void* alloc(size_t bytes, uint32_t caps);  // null on failure; never falls back to other caps
BOBO_INLINE void* calloc(size_t count, size_t size, uint32_t caps);
BOBO_INLINE void* realloc(void* ptr, size_t bytes, uint32_t caps);
BOBO_INLINE void* alloc_aligned(size_t alignment, size_t bytes, uint32_t caps);
// Try `first`, then `second` (e.g. PSRAM, else the default pool).
BOBO_INLINE void* alloc_prefer(size_t bytes, uint32_t first, uint32_t second);
BOBO_INLINE void* calloc_prefer(size_t count, size_t size, uint32_t first, uint32_t second);
BOBO_INLINE void* realloc_prefer(void* ptr, size_t bytes, uint32_t first, uint32_t second);
BOBO_INLINE void free(void* ptr);

// Statistics over all heaps that have every flag in `caps`.
BOBO_INLINE size_t free_size(uint32_t caps);
BOBO_INLINE size_t largest_free_block(uint32_t caps);
BOBO_INLINE size_t min_free_size(uint32_t caps);  // sum of per-heap low-water marks since boot
BOBO_INLINE size_t total_size(uint32_t caps);

struct HeapStats {
  size_t total = 0, free = 0, largest = 0, minFree = 0;
};
BOBO_INLINE HeapStats stats(uint32_t caps);

}  // namespace bobo::mem

#include <bobo_backend/mem.h>
