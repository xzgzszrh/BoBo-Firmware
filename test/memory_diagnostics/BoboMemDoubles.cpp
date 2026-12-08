// HalMemory reads the heaps through bobo-hal (bobo::mem, lib/bobo-hal/host declares it on the PC). Route those
// calls to this test's capability-checking heap_caps doubles (HeapStatsTest.cpp), unchanged.
#include <bobo/mem.h>
#include <esp_heap_caps.h>

namespace bobo::mem {
size_t free_size(uint32_t caps) { return heap_caps_get_free_size(caps); }
size_t total_size(uint32_t caps) { return heap_caps_get_total_size(caps); }
size_t min_free_size(uint32_t caps) { return heap_caps_get_minimum_free_size(caps); }
size_t largest_free_block(uint32_t caps) { return heap_caps_get_largest_free_block(caps); }
void* alloc(size_t bytes, uint32_t caps) { return heap_caps_malloc(bytes, caps); }
void free(void* ptr) { heap_caps_free(ptr); }
}  // namespace bobo::mem
