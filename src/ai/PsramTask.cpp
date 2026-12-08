#include "PsramTask.h"

#include <bobo/mem.h>

namespace voice {

bobo::os::TaskHandle PsramTask::start(void (*fn)(void*), const char* name, void* arg, unsigned priority,
                                      bobo::os::Core core) {
  if (!stack_) stack_ = static_cast<bobo::os::StackWord*>(bobo::mem::alloc(stackBytes_, bobo::mem::Psram));
  if (!stack_) return nullptr;
  if (last_) {
    // The previous run suspends itself right after its last line.
    for (int i = 0; !bobo::os::task_suspended(last_) && i < 100; ++i) bobo::os::sleep_ms(2);
    if (!bobo::os::task_suspended(last_)) return nullptr;
    // Let it finish switching out, so the delete below takes effect at once
    // instead of being deferred to the idle task.
    bobo::os::sleep_ms(2);
    bobo::os::task_delete(last_);
    last_ = nullptr;
  }
  // A BoBo priority fits TaskSpec's byte (os.h). Telling the compiler so keeps the ESP32 code as it was with
  // FreeRTOS' UBaseType_t here (no re-truncation of the argument).
  if (priority > 0xff) __builtin_unreachable();
  last_ = bobo::os::spawn_static({name, stackBytes_, static_cast<uint8_t>(priority), core}, fn, arg, stack_, &tcb_);
  return last_;
}

void PsramTask::finish() {
  for (;;) bobo::os::task_suspend_self();
}

void PsramTask::release() {
#if defined(BOBO_LITE) && BOBO_LITE
  if (last_) {
    // As in start(): the run parks itself right after its last line.
    for (int i = 0; !bobo::os::task_suspended(last_) && i < 100; ++i) bobo::os::sleep_ms(2);
    if (!bobo::os::task_suspended(last_)) return;  // still running: keep its stack
    bobo::os::sleep_ms(2);
    bobo::os::task_delete(last_);
    last_ = nullptr;
  }
  bobo::mem::free(stack_);
  stack_ = nullptr;
#endif
}

}  // namespace voice
