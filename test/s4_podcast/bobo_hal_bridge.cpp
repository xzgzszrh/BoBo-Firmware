// bobo-hal on the host for the s4_podcast / s4_catalog tests: the production
// code calls bobo::os / bobo::mem; here they are the doubles of fixture.h, so a podcast worker is still
// started by xTaskCreate and run by runTask() (and must still end in vTaskDelete) as before the codemod.
#include <bobo/mem.h>
#include <bobo/os.h>

#include "fixture.h"

namespace bobo::mem {
void* alloc(size_t bytes, uint32_t caps) { return heap_caps_malloc(bytes, static_cast<int>(caps)); }
void* realloc(void* ptr, size_t bytes, uint32_t caps) { return heap_caps_realloc(ptr, bytes, static_cast<int>(caps)); }
void free(void* ptr) { heap_caps_free(ptr); }
}  // namespace bobo::mem

namespace bobo::os {
bool spawn(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle) {
  return xTaskCreate(entry, spec.name, static_cast<int>(spec.stackBytes), arg, spec.priority, handle) == pdPASS;
}
void task_exit() { vTaskDelete(nullptr); }
}  // namespace bobo::os
