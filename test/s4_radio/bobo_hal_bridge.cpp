// bobo-hal on the host for the s4_radio test: RadioWire.cpp calls bobo::mem;
// here that is the heap_caps double of platform.h (force-included), so allocation counting and the
// out-of-memory fault work as before the codemod.
#include <bobo/mem.h>

namespace bobo::mem {
void* alloc(size_t bytes, uint32_t caps) { return heap_caps_malloc(bytes, static_cast<int>(caps)); }
void free(void* ptr) { heap_caps_free(ptr); }
}  // namespace bobo::mem
