#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
namespace HalMemory {
using PsramBuffer = std::unique_ptr<uint8_t[]>;
inline size_t largest = 0;
inline PsramBuffer allocatePsram(size_t n) { largest = std::max(largest, n); return PsramBuffer(new uint8_t[n]); }
struct Heap {size_t freeBytes=0,largestBlockBytes=0,totalBytes=0;};
inline Heap getDefaultHeap(){return {};} inline Heap getPsramHeap(){return {};}
}
