#include "HalMemory.h"

#include <bobo/mem.h>

#include <cstdint>

namespace {
HalMemory::HeapStats readHeapStats(uint32_t capabilities) {
  return {bobo::mem::free_size(capabilities), bobo::mem::total_size(capabilities),
          bobo::mem::min_free_size(capabilities), bobo::mem::largest_free_block(capabilities)};
}
}  // namespace

HalMemory::HeapStats HalMemory::getDefaultHeap() { return readHeapStats(bobo::mem::Default); }

HalMemory::HeapStats HalMemory::getInternalHeap() { return readHeapStats(bobo::mem::Internal); }

HalMemory::HeapStats HalMemory::getInternal8BitHeap() { return readHeapStats(bobo::mem::Internal | bobo::mem::Byte); }

HalMemory::HeapStats HalMemory::getPsramHeap() { return readHeapStats(bobo::mem::Psram); }

void HalMemory::PsramDeleter::operator()(uint8_t* buffer) const { bobo::mem::free(buffer); }

HalMemory::PsramBuffer HalMemory::allocatePsram(size_t bytes) {
  // Capability allocation is required to keep image caches out of internal RAM;
  // the owning handle releases this block through the matching heap API.
  return PsramBuffer(static_cast<uint8_t*>(bobo::mem::alloc(bytes, bobo::mem::Psram | bobo::mem::Byte)));
}
