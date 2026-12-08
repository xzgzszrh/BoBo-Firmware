#include <HalMemory.h>
#include <esp_heap_caps.h>

#include <cassert>
#include <cstdio>
#include <utility>

namespace {
uint32_t expectedCaps;
unsigned reads;
unsigned allocations;
unsigned frees;
bool failAllocation;
uint8_t buffer[4];

void checkCaps(uint32_t caps) {
  assert(caps == expectedCaps);
  ++reads;
}

void checkHeap(HalMemory::HeapStats (*read)(), uint32_t caps) {
  expectedCaps = caps;
  reads = 0;
  const auto stats = read();
  assert(reads == 4);
  assert(stats.freeBytes == 85000);
  assert(stats.totalBytes == 270000);
  assert(stats.minFreeBytes == 1068);
  assert(stats.largestBlockBytes == 30000);
}
}  // namespace

size_t heap_caps_get_free_size(uint32_t caps) {
  checkCaps(caps);
  return 85000;
}
size_t heap_caps_get_total_size(uint32_t caps) {
  checkCaps(caps);
  return 270000;
}
size_t heap_caps_get_minimum_free_size(uint32_t caps) {
  checkCaps(caps);
  return 1068;
}
size_t heap_caps_get_largest_free_block(uint32_t caps) {
  checkCaps(caps);
  return 30000;
}
void* heap_caps_malloc(size_t bytes, uint32_t caps) {
  assert(bytes == sizeof(buffer));
  assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  ++allocations;
  return failAllocation ? nullptr : buffer;
}
void heap_caps_free(void* ptr) {
  assert(ptr == buffer);
  ++frees;
}

int main() {
  checkHeap(HalMemory::getDefaultHeap, MALLOC_CAP_DEFAULT);
  checkHeap(HalMemory::getInternalHeap, MALLOC_CAP_INTERNAL);
  checkHeap(HalMemory::getInternal8BitHeap, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  checkHeap(HalMemory::getPsramHeap, MALLOC_CAP_SPIRAM);
  assert(allocations == 0);

  {
    auto first = HalMemory::allocatePsram(sizeof(buffer));
    assert(first.get() == buffer);
    auto second = std::move(first);
    assert(!first && second.get() == buffer);
    assert(allocations == 1 && frees == 0);
  }
  assert(frees == 1);
  failAllocation = true;
  {
    auto failed = HalMemory::allocatePsram(sizeof(buffer));
    assert(!failed);
  }
  assert(allocations == 2 && frees == 1);
  std::puts("PASS: heap capability masks, diagnostic fields, no snapshot allocations, PSRAM ownership/no fallback");
}
