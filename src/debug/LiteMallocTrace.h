#pragma once

#include <Print.h>

// BoBoLite bring-up: prints the recorded heap allocations of 1 KB or more (LiteMallocTrace.cpp;
// active only in a build with BOBO_LITE_MALLOC_TRACE=1 and the linker's --wrap flags).
namespace litetrace {
void dump(Print& out);
// Allocations of 1 KB or more recorded so far (0 without the trace): tags the boot stages (LITEMEM).
uint32_t count();
}  // namespace litetrace
