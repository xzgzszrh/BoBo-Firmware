// bobo-hal on the host for the s4_playback adapter test: the production code
// calls bobo::os / bobo::mem; here they are the FreeRTOS / heap_caps doubles of sim.h (force-included), so
// the test keeps counting heap calls and injecting lane / queue failures exactly as before the codemod.
#include <bobo/mem.h>
#include <bobo/os.h>

namespace bobo::mem {
void* alloc(size_t bytes, uint32_t caps) { return heap_caps_malloc(bytes, static_cast<int>(caps)); }
void* realloc(void* ptr, size_t bytes, uint32_t caps) { return heap_caps_realloc(ptr, bytes, static_cast<int>(caps)); }
void free(void* ptr) { heap_caps_free(ptr); }
}  // namespace bobo::mem

namespace bobo::os {
void sleep_ticks(Ticks ticks) { vTaskDelay(ticks); }
void sleep_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
bool queue_send(QueueHandle q, const void* item, Ticks wait) {
  xQueueSend(static_cast<QueueHandle_t>(q), item, wait);
  return true;
}
bool queue_recv(QueueHandle q, void* item, Ticks wait) {
  return xQueueReceive(static_cast<QueueHandle_t>(q), item, wait);
}
void queue_destroy(QueueHandle q) {
  vQueueDelete(static_cast<QueueHandle_t>(q));
  delete static_cast<QueueHandle_t>(q);
}
// LocalPlayback's gate / ack / inbox, its worker and the output clock. The host's Static* storage is
// opaque, so the sim objects live on the heap (freed again on destroy; the gate lives as long as the test).
int64_t now_us_i64() { return esp_timer_get_time(); }
MutexHandle mutex_create_static(StaticMutex*) { return xSemaphoreCreateMutexStatic(new StaticSemaphore_t); }
bool mutex_lock(MutexHandle m, Ticks wait) {
  xSemaphoreTake(static_cast<SemaphoreHandle_t>(m), wait);
  return true;
}
bool mutex_unlock(MutexHandle m) {
  xSemaphoreGive(static_cast<SemaphoreHandle_t>(m));
  return true;
}
SemaphoreHandle sem_create_binary_static(StaticSemaphore*) {
  auto* s = new StaticSemaphore_t;
  SemaphoreHandle h = xSemaphoreCreateBinaryStatic(s);
  if (!h) delete s;
  return h;
}
void sem_destroy(SemaphoreHandle s) {
  vSemaphoreDelete(static_cast<SemaphoreHandle_t>(s));
  delete static_cast<SemaphoreHandle_t>(s);
}
bool sem_take(SemaphoreHandle s, Ticks wait) {
  xSemaphoreTake(static_cast<SemaphoreHandle_t>(s), wait);
  return true;
}
bool sem_give(SemaphoreHandle s) {
  xSemaphoreGive(static_cast<SemaphoreHandle_t>(s));
  return true;
}
QueueHandle queue_create_static(uint32_t depth, uint32_t itemBytes, uint8_t* buffer, StaticQueue*) {
  auto* q = new StaticQueue_t;
  QueueHandle h = xQueueCreateStatic(static_cast<int>(depth), static_cast<int>(itemBytes), buffer, q);
  if (!h) delete q;
  return h;
}
bool spawn_caps(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle, uint32_t memCaps) {
  return xTaskCreatePinnedToCoreWithCaps(entry, spec.name, spec.stackBytes, arg, spec.priority, handle,
                                         static_cast<int>(spec.core), static_cast<int>(memCaps)) == pdPASS;
}
}  // namespace bobo::os
