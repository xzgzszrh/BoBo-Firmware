#pragma once
// Host double: the font allocator is plain malloc.
#include <cstdlib>

inline void* fiFontMalloc(const size_t size) { return std::malloc(size); }
inline void fiFontFree(void* p) { std::free(p); }
