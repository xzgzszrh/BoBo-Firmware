#pragma once

#include <bobo/os.h>

#include <cstdint>

namespace voice {

// A task whose stack lives in PSRAM, allocated on the first start and reused
// by every later run. Starting it never takes (or fragments) internal RAM:
// only the small control block lives in internal RAM, inside this object.
// A voice chat used to allocate and free 24 KB of internal stacks per
// session, and after a few hours of reading the heap was too fragmented to
// start one. Portable (bobo::os / bobo::mem).
//
// Code running on such a task must not touch flash (NVS, partition writes):
// the flash driver aborts when the cache is disabled from a PSRAM stack.
class PsramTask {
 public:
  explicit PsramTask(uint32_t stackBytes) : stackBytes_(stackBytes) {}
  PsramTask(const PsramTask&) = delete;
  PsramTask& operator=(const PsramTask&) = delete;

  // The task function must end with PsramTask::finish(), never
  // bobo::os::task_exit(). Waits briefly for the previous run to finish; null
  // on failure.
  bobo::os::TaskHandle start(void (*fn)(void*), const char* name, void* arg, unsigned priority, bobo::os::Core core);

  // Parks the calling task; the next start() deletes it. A self-deleted task
  // stays on the kernel's termination list until the idle task gets to it,
  // and reusing its control block before then would corrupt that list.
  [[noreturn]] static void finish();

  // BoBoLite (BOBO_LITE: no PSRAM, so this "PSRAM" stack is internal RAM, see
  // bobo::mem): waits briefly for the last run to park, deletes it and frees the
  // stack, so an idle feature holds none of the scarce internal RAM; the next
  // start() allocates it again. Never from the task itself. Elsewhere a no-op:
  // the stack stays for the next run, as above.
  void release();

 private:
  const uint32_t stackBytes_;
  bobo::os::StackWord* stack_ = nullptr;
  bobo::os::StaticTask tcb_{};
  bobo::os::TaskHandle last_ = nullptr;
};

}  // namespace voice
