// bobo-hal: tasks, delays, task notifications, mutexes, semaphores, queues and the monotonic clock.
// The interface; the backend (<bobo_backend/os.h>) implements it.
//
// Types and constants come from the backend (<bobo_backend/os_types.h>):
//   Ticks            scheduler ticks. Timeouts are Ticks built with ms(), kForever or kNoWait, so the
//                    millisecond -> tick conversion happens at compile time (ESP32: pdMS_TO_TICKS).
//   TaskHandle       a task                     StaticTask   storage for spawn_static()
//   MutexHandle      a mutex                    RecursiveMutexHandle  a mutex the owner may re-take
//   SemaphoreHandle  binary / counting semaphore
//   QueueHandle      fixed-size item queue      IsrYield     "a higher-priority task was woken" flag
//   Core             Any, Background (ESP32: core 0, with Wi-Fi), App (ESP32: core 1, the Arduino loop)
//   StackWord        element type of a task stack given to spawn_static()
//   StaticMutex, StaticSemaphore, StaticQueue   caller-provided storage for the *_create_static() calls
// On ESP32 the handle types are the FreeRTOS handles themselves (no wrapper objects), and every function
// below forwards to the FreeRTOS call it replaces.
#pragma once

#include <bobo/hal.h>
#include <bobo_backend/os_types.h>

#include <cstddef>
#include <cstdint>

namespace bobo::os {

// ---- monotonic clock ---------------------------------------------------------------------------------
BOBO_INLINE uint32_t now_ms();  // milliseconds since boot, wraps after ~49 days
BOBO_INLINE uint64_t now_us();  // microseconds since boot
// Microseconds since boot in 32 bits (wraps after ~71.6 minutes), for timing short intervals such as the
// per-glyph statistics on a hot path. ESP32 = Arduino micros() itself (the truncated esp_timer_get_time()).
BOBO_INLINE uint32_t now_us32();

// ---- delays -------------------------------------------------------------------------------------------
BOBO_INLINE void sleep_ms(uint32_t milliseconds);  // block the calling task for at least this long
BOBO_INLINE void sleep_ticks(Ticks ticks);         // sleep_ticks(1): let lower-priority tasks run once
BOBO_INLINE void yield();                          // reschedule without sleeping

// ---- tasks --------------------------------------------------------------------------------------------
struct TaskSpec {
  const char* name;
  uint32_t stackBytes;
  // BoBo task priority. ESP32: the FreeRTOS priority, unchanged (1 = background worker). Other backends
  // map it onto their scheduler keeping the order.
  uint8_t priority;
  Core core;
};

// Task priorities by role. The order is the contract, the values are ESP32's: the UI loop
// and the render task are the lowest of BoBo's own tasks, everything on the audio path is above them, so a long
// redraw cannot starve the PCM stream (a 166 ms full-page render dropped audio on SiFli while the UI thread was
// mapped above the audio tasks).
//   kPriorityUi         the entry point's main loop and the render task (ESP32: Arduino's loopTask runs at 1)
//   kPriorityAudioFeed  tasks that feed the audio path: decoders (local_media), the Bluetooth module service
//   kPriorityAudioIo    the PCM link tasks (VoiceAudio voice_rx / voice_tx)
// A backend maps BoBo priorities onto its scheduler keeping the order, and runs the entry point's UI loop at the
// level it maps kPriorityUi to.
inline constexpr uint8_t kPriorityUi = 1;
inline constexpr uint8_t kPriorityAudioFeed = 4;
inline constexpr uint8_t kPriorityAudioIo = 10;

// Creates and starts a task. `handle` (optional) receives the task handle. False when it could not be
// created (no memory).
BOBO_INLINE bool spawn(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle = nullptr);
// Same with caller-provided stack and control block (e.g. a stack in PSRAM); returns the handle or null.
BOBO_INLINE TaskHandle spawn_static(const TaskSpec& spec, void (*entry)(void*), void* arg, StackWord* stack,
                                    StaticTask* storage);
BOBO_INLINE void task_exit();                   // ends the calling task (a task entry must not return)
BOBO_INLINE void task_delete(TaskHandle task);  // ends another task
BOBO_INLINE TaskHandle current_task();
BOBO_INLINE const char* current_task_name();
// The calling task is the firmware's UI loop (the task main.cpp's loop() runs on; ESP32: Arduino's loopTask).
// Ask this instead of comparing task names.
BOBO_INLINE bool is_ui_task();
// Fewest bytes of stack the task has had left (task == nullptr: the calling task).
BOBO_INLINE uint32_t stack_low_water(TaskHandle task);

// Direct-to-task notification used as a light counting semaphore.
BOBO_INLINE void notify_give(TaskHandle task);
// Same effect as notify_give (increments the count); kept as its own call because existing code used the
// generic FreeRTOS form and stays byte-identical this way.
BOBO_INLINE void notify_increment(TaskHandle task);
// Waits for the count to be non-zero, then decrements it (or clears it when clearOnExit). Returns the count
// before that, 0 on timeout.
BOBO_INLINE uint32_t notify_take(bool clearOnExit, Ticks wait);

// ---- mutex ----------------------------------------------------------------------------------------------
BOBO_INLINE MutexHandle mutex_create();  // null when out of memory
BOBO_INLINE void mutex_destroy(MutexHandle m);
BOBO_INLINE bool mutex_lock(MutexHandle m, Ticks wait = kForever);  // false on timeout
BOBO_INLINE bool mutex_unlock(MutexHandle m);
BOBO_INLINE TaskHandle mutex_holder(MutexHandle m);  // owner, or null when free

BOBO_INLINE RecursiveMutexHandle rmutex_create();
BOBO_INLINE void rmutex_destroy(RecursiveMutexHandle m);
BOBO_INLINE bool rmutex_lock(RecursiveMutexHandle m, Ticks wait = kForever);
BOBO_INLINE bool rmutex_unlock(RecursiveMutexHandle m);
BOBO_INLINE TaskHandle rmutex_holder(RecursiveMutexHandle m);

// Scope lock for new code (no allocation; holds only the handle).
class LockGuard {
 public:
  explicit LockGuard(MutexHandle m) : m_(m) { mutex_lock(m_); }
  ~LockGuard() { mutex_unlock(m_); }
  LockGuard(const LockGuard&) = delete;
  LockGuard& operator=(const LockGuard&) = delete;

 private:
  MutexHandle m_;
};

// ---- semaphore ------------------------------------------------------------------------------------------
BOBO_INLINE SemaphoreHandle sem_create_binary();  // starts empty
BOBO_INLINE SemaphoreHandle sem_create_counting(uint32_t max, uint32_t initial);
BOBO_INLINE void sem_destroy(SemaphoreHandle s);
BOBO_INLINE bool sem_take(SemaphoreHandle s, Ticks wait);
BOBO_INLINE bool sem_give(SemaphoreHandle s);
BOBO_INLINE bool sem_give_from_isr(SemaphoreHandle s, IsrYield* woken);

// ---- queue ----------------------------------------------------------------------------------------------
BOBO_INLINE QueueHandle queue_create(uint32_t depth, uint32_t itemBytes);  // null when out of memory
BOBO_INLINE void queue_destroy(QueueHandle q);
BOBO_INLINE bool queue_send(QueueHandle q, const void* item, Ticks wait);  // copies itemBytes
BOBO_INLINE bool queue_send_from_isr(QueueHandle q, const void* item, IsrYield* woken);
BOBO_INLINE bool queue_recv(QueueHandle q, void* item, Ticks wait);
BOBO_INLINE uint32_t queue_waiting(QueueHandle q);

// ---- What the shared audio code still did with FreeRTOS directly ----------------------------------------
// Microseconds since boot as a signed 64-bit count (esp_timer_get_time's type: code keeping signed deadlines and
// differences stays as it was). Same clock as now_us().
BOBO_INLINE int64_t now_us_i64();
// Creates and starts a task whose stack comes from heap memory with `memCaps` (bobo::mem caps, e.g. Psram | Byte);
// the system allocates (and on failure frees) stack and control block. False when it could not be created.
BOBO_INLINE bool spawn_caps(const TaskSpec& spec, void (*entry)(void*), void* arg, TaskHandle* handle, uint32_t memCaps);
// The task is suspended (it parked itself with task_suspend_self): it can be deleted and its static storage reused.
BOBO_INLINE bool task_suspended(TaskHandle task);
// Suspends the calling task until another task deletes (or resumes) it.
BOBO_INLINE void task_suspend_self();
// Mutex, binary semaphore and queue in caller-provided storage (no heap): a never-null handle on the device.
BOBO_INLINE MutexHandle mutex_create_static(StaticMutex* storage);
BOBO_INLINE SemaphoreHandle sem_create_binary_static(StaticSemaphore* storage);  // starts empty
BOBO_INLINE QueueHandle queue_create_static(uint32_t depth, uint32_t itemBytes, uint8_t* buffer, StaticQueue* storage);

}  // namespace bobo::os

#include <bobo_backend/os.h>
