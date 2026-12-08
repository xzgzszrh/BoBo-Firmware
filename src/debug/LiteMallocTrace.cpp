// BoBoLite bring-up (BOBO_LITE_MALLOC_TRACE=1 plus the linker's --wrap flags, set only in a debug env):
// records every heap allocation of 1 KB or more - size, address and three return addresses - in a small
// ring, which CMD:MTRACE prints (debug/SerialCommands.cpp). Nothing is printed from inside an allocation.
// Map the addresses with xtensa-esp32s3-elf-addr2line -pfiaC -e firmware.elf.
#include "LiteMallocTrace.h"

#if defined(BOBO_LITE_MALLOC_TRACE) && BOBO_LITE_MALLOC_TRACE
#include <esp_cpu_utils.h>
#include <esp_debug_helpers.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace {
struct Record {
  uint32_t size;
  uint32_t addr;
  uint32_t pc[3];
};
// The first kRecords are kept (boot's long-lived blocks come first); later ones are only counted.
#ifndef BOBO_LITE_MALLOC_TRACE_RECORDS
#define BOBO_LITE_MALLOC_TRACE_RECORDS 360
#endif
constexpr int kRecords = BOBO_LITE_MALLOC_TRACE_RECORDS;
Record g_records[kRecords];
std::atomic<uint32_t> g_count{0};
#ifndef BOBO_LITE_MALLOC_TRACE_MIN
#define BOBO_LITE_MALLOC_TRACE_MIN 1024
#endif
constexpr size_t kMinBytes = BOBO_LITE_MALLOC_TRACE_MIN;

void note(const size_t size, const void* p) {
  if (size < kMinBytes || p == nullptr || xPortInIsrContext()) return;
  const uint32_t i = g_count.fetch_add(1, std::memory_order_relaxed);
  if (i >= static_cast<uint32_t>(kRecords)) return;
  Record& r = g_records[i];
  r.size = static_cast<uint32_t>(size);
  r.addr = reinterpret_cast<uint32_t>(p);
  r.pc[0] = r.pc[1] = r.pc[2] = 0;
  esp_backtrace_frame_t frame = {};
  esp_backtrace_get_start(&frame.pc, &frame.sp, &frame.next_pc);
  // Frame 0 is note(), 1 the wrapper: keep the next three.
  for (int depth = 0, kept = 0; depth < 6 && kept < 3; ++depth) {
    if (depth >= 2) r.pc[kept++] = esp_cpu_process_stack_pc(frame.pc);
    if (!esp_backtrace_get_next_frame(&frame) || frame.pc == 0) break;
  }
}
}  // namespace

extern "C" {
void* __real_malloc(size_t size);
void* __real_calloc(size_t n, size_t size);
void* __real_realloc(void* ptr, size_t size);
void* __real_heap_caps_malloc(size_t size, uint32_t caps);
void* __real_heap_caps_calloc(size_t n, size_t size, uint32_t caps);
void* __real_heap_caps_realloc(void* ptr, size_t size, uint32_t caps);
void* __real_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps);

void* __wrap_malloc(size_t size) {
  void* p = __real_malloc(size);
  note(size, p);
  return p;
}
void* __wrap_calloc(size_t n, size_t size) {
  void* p = __real_calloc(n, size);
  note(n * size, p);
  return p;
}
void* __wrap_realloc(void* ptr, size_t size) {
  void* p = __real_realloc(ptr, size);
  note(size, p);
  return p;
}
void* __wrap_heap_caps_malloc(size_t size, uint32_t caps) {
  void* p = __real_heap_caps_malloc(size, caps);
  note(size, p);
  return p;
}
void* __wrap_heap_caps_calloc(size_t n, size_t size, uint32_t caps) {
  void* p = __real_heap_caps_calloc(n, size, caps);
  note(n * size, p);
  return p;
}
void* __wrap_heap_caps_realloc(void* ptr, size_t size, uint32_t caps) {
  void* p = __real_heap_caps_realloc(ptr, size, caps);
  note(size, p);
  return p;
}
void* __wrap_heap_caps_aligned_alloc(size_t alignment, size_t size, uint32_t caps) {
  void* p = __real_heap_caps_aligned_alloc(alignment, size, caps);
  note(size, p);
  return p;
}
}  // extern "C"

namespace litetrace {
void dump(Print& out) {
  const uint32_t count = g_count.load(std::memory_order_relaxed);
  const uint32_t kept = count < static_cast<uint32_t>(kRecords) ? count : static_cast<uint32_t>(kRecords);
  out.printf("MTRACE:BEGIN %u allocations >= %u B (first %u kept)\n", static_cast<unsigned>(count),
             static_cast<unsigned>(kMinBytes), static_cast<unsigned>(kept));
  for (uint32_t i = 0; i < kept; ++i) {
    const Record& r = g_records[i];
    out.printf("MT %u %u 0x%08x 0x%08x 0x%08x 0x%08x\n", static_cast<unsigned>(i), static_cast<unsigned>(r.size),
               static_cast<unsigned>(r.addr), static_cast<unsigned>(r.pc[0]), static_cast<unsigned>(r.pc[1]),
               static_cast<unsigned>(r.pc[2]));
  }
  out.println("MTRACE:END");
}
uint32_t count() { return g_count.load(std::memory_order_relaxed); }
}  // namespace litetrace
#else
namespace litetrace {
void dump(Print& out) { out.println("ERR:MTRACE not compiled (BOBO_LITE_MALLOC_TRACE)"); }
uint32_t count() { return 0; }
}  // namespace litetrace
#endif
