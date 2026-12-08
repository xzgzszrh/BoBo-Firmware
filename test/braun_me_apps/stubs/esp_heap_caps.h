#pragma once
// Host double: no PSRAM, so FontDecompressor keeps its hot-group path.
#include <cstddef>
#include <cstdlib>

#define MALLOC_CAP_SPIRAM 0x400
inline size_t heap_caps_get_total_size(unsigned) { return 0; }
inline void* heap_caps_malloc(const size_t size, unsigned) { return std::malloc(size); }
inline void* heap_caps_calloc(const size_t n, const size_t size, unsigned) { return std::calloc(n, size); }
inline void heap_caps_free(void* p) { std::free(p); }
