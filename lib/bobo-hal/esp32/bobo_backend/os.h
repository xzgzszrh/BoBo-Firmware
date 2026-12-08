// bobo-hal ESP32 backend for <bobo/os.h>: each function is the FreeRTOS / ESP-IDF / Arduino-core call it
// stands for, always inlined (BOBO_INLINE). Included at the end of <bobo/os.h>; do not include directly.
#pragma once

#include <cstring>
#include <type_traits>

#include <esp_timer.h>
#include <freertos/idf_additions.h>

// Arduino-ESP32 core (cores/esp32/esp32-hal-misc.c). Declared here instead of including Arduino.h so
// that code using bobo-hal does not pull in the Arduino API.
extern "C" unsigned long millis(void);
extern "C" unsigned long micros(void);

namespace bobo::os {

BOBO_INLINE uint32_t now_ms() { return static_cast<uint32_t>(millis()); }
BOBO_INLINE uint64_t now_us() { return static_cast<uint64_t>(esp_timer_get_time()); }
BOBO_INLINE uint32_t now_us32() { return static_cast<uint32_t>(micros()); }

BOBO_INLINE void sleep_ms(uint32_t milliseconds) { vTaskDelay(pdMS_TO_TICKS(milliseconds)); }
BOBO_INLINE void sleep_ticks(Ticks ticks) { vTaskDelay(ticks); }
BOBO_INLINE void yield() { taskYIELD(); }

BOBO_INLINE bool spawn(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle) {
  return xTaskCreatePinnedToCore(entry, spec.name, spec.stackBytes, arg, spec.priority, handle,
                                 static_cast<BaseType_t>(spec.core)) == pdPASS;
}
BOBO_INLINE TaskHandle spawn_static(const TaskSpec& spec, void (*entry)(void*), void* arg, StackWord* stack,
                                    StaticTask* storage) {
  return xTaskCreateStaticPinnedToCore(entry, spec.name, spec.stackBytes, arg, spec.priority, stack, storage,
                                       static_cast<BaseType_t>(spec.core));
}
BOBO_INLINE void task_exit() { vTaskDelete(nullptr); }
BOBO_INLINE void task_delete(TaskHandle task) { vTaskDelete(task); }

// The audio-path additions: the FreeRTOS / ESP-IDF calls themselves.
BOBO_INLINE int64_t now_us_i64() { return esp_timer_get_time(); }
BOBO_INLINE bool spawn_caps(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle,
                            uint32_t memCaps) {
  return xTaskCreatePinnedToCoreWithCaps(entry, spec.name, spec.stackBytes, arg, spec.priority, handle,
                                         static_cast<BaseType_t>(spec.core), memCaps) == pdPASS;
}
BOBO_INLINE bool task_suspended(TaskHandle task) { return eTaskGetState(task) == eSuspended; }
BOBO_INLINE void task_suspend_self() { vTaskSuspend(nullptr); }
BOBO_INLINE MutexHandle mutex_create_static(StaticMutex* storage) { return xSemaphoreCreateMutexStatic(storage); }
BOBO_INLINE SemaphoreHandle sem_create_binary_static(StaticSemaphore* storage) {
  return xSemaphoreCreateBinaryStatic(storage);
}
BOBO_INLINE QueueHandle queue_create_static(uint32_t depth, uint32_t itemBytes, uint8_t* buffer, StaticQueue* storage) {
  return xQueueCreateStatic(depth, itemBytes, buffer, storage);
}
BOBO_INLINE TaskHandle current_task() { return xTaskGetCurrentTaskHandle(); }
BOBO_INLINE const char* current_task_name() { return pcTaskGetName(nullptr); }
BOBO_INLINE bool is_ui_task() {
  const char* name = pcTaskGetName(nullptr);
  return strcmp(name ? name : "?", "loopTask") == 0;
}
// ESP-IDF counts task stacks in bytes (StackType_t is uint8_t), so the high-water mark is in bytes.
BOBO_INLINE uint32_t stack_low_water(TaskHandle task) {
  return static_cast<uint32_t>(uxTaskGetStackHighWaterMark(task));
}

BOBO_INLINE void notify_give(TaskHandle task) { xTaskNotifyGive(task); }
BOBO_INLINE void notify_increment(TaskHandle task) { xTaskNotify(task, 1, eIncrement); }
BOBO_INLINE uint32_t notify_take(bool clearOnExit, Ticks wait) {
  return ulTaskNotifyTake(clearOnExit ? pdTRUE : pdFALSE, wait);
}

BOBO_INLINE MutexHandle mutex_create() { return xSemaphoreCreateMutex(); }
BOBO_INLINE void mutex_destroy(MutexHandle m) { vSemaphoreDelete(m); }
BOBO_INLINE bool mutex_lock(MutexHandle m, Ticks wait) { return xSemaphoreTake(m, wait) == pdTRUE; }
BOBO_INLINE bool mutex_unlock(MutexHandle m) { return xSemaphoreGive(m) == pdTRUE; }
BOBO_INLINE TaskHandle mutex_holder(MutexHandle m) { return xSemaphoreGetMutexHolder(m); }

BOBO_INLINE RecursiveMutexHandle rmutex_create() { return xSemaphoreCreateRecursiveMutex(); }
BOBO_INLINE void rmutex_destroy(RecursiveMutexHandle m) { vSemaphoreDelete(m); }
BOBO_INLINE bool rmutex_lock(RecursiveMutexHandle m, Ticks wait) { return xSemaphoreTakeRecursive(m, wait) == pdTRUE; }
BOBO_INLINE bool rmutex_unlock(RecursiveMutexHandle m) { return xSemaphoreGiveRecursive(m) == pdTRUE; }
BOBO_INLINE TaskHandle rmutex_holder(RecursiveMutexHandle m) { return xSemaphoreGetMutexHolder(m); }

BOBO_INLINE SemaphoreHandle sem_create_binary() { return xSemaphoreCreateBinary(); }
BOBO_INLINE SemaphoreHandle sem_create_counting(uint32_t max, uint32_t initial) {
  return xSemaphoreCreateCounting(max, initial);
}
BOBO_INLINE void sem_destroy(SemaphoreHandle s) { vSemaphoreDelete(s); }
BOBO_INLINE bool sem_take(SemaphoreHandle s, Ticks wait) { return xSemaphoreTake(s, wait) == pdTRUE; }
BOBO_INLINE bool sem_give(SemaphoreHandle s) { return xSemaphoreGive(s) == pdTRUE; }
BOBO_INLINE bool sem_give_from_isr(SemaphoreHandle s, IsrYield* woken) {
  return xSemaphoreGiveFromISR(s, woken) == pdTRUE;
}

BOBO_INLINE QueueHandle queue_create(uint32_t depth, uint32_t itemBytes) { return xQueueCreate(depth, itemBytes); }
BOBO_INLINE void queue_destroy(QueueHandle q) { vQueueDelete(q); }
BOBO_INLINE bool queue_send(QueueHandle q, const void* item, Ticks wait) { return xQueueSend(q, item, wait) == pdTRUE; }
BOBO_INLINE bool queue_send_from_isr(QueueHandle q, const void* item, IsrYield* woken) {
  return xQueueSendFromISR(q, item, woken) == pdTRUE;
}
BOBO_INLINE bool queue_recv(QueueHandle q, void* item, Ticks wait) { return xQueueReceive(q, item, wait) == pdTRUE; }
BOBO_INLINE uint32_t queue_waiting(QueueHandle q) { return static_cast<uint32_t>(uxQueueMessagesWaiting(q)); }

}  // namespace bobo::os

// Compile-time proof that types and constants are the FreeRTOS ones (no code or data is emitted; see the
// note in mem.h on why this is not a .cpp).
static_assert(std::is_same_v<bobo::os::Ticks, TickType_t>, "Ticks are FreeRTOS ticks");
static_assert(std::is_same_v<bobo::os::TaskHandle, TaskHandle_t>, "TaskHandle is the FreeRTOS handle");
static_assert(std::is_same_v<bobo::os::MutexHandle, SemaphoreHandle_t>, "MutexHandle is the FreeRTOS handle");
static_assert(std::is_same_v<bobo::os::QueueHandle, QueueHandle_t>, "QueueHandle is the FreeRTOS handle");
static_assert(bobo::os::kForever == portMAX_DELAY, "kForever is portMAX_DELAY");
static_assert(bobo::os::ms(1000) == pdMS_TO_TICKS(1000), "ms() is pdMS_TO_TICKS");
static_assert(static_cast<BaseType_t>(bobo::os::Core::Any) == tskNO_AFFINITY, "Core::Any is tskNO_AFFINITY");
static_assert(static_cast<BaseType_t>(bobo::os::Core::Background) == 0, "Core::Background is core 0");
static_assert(static_cast<BaseType_t>(bobo::os::Core::App) == 1, "Core::App is core 1");
static_assert(std::is_trivially_copyable_v<bobo::os::TaskSpec> && sizeof(bobo::os::TaskSpec) <= 16,
              "TaskSpec is a plain aggregate the compiler folds into the call");
