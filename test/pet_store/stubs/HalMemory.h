#pragma once
#include <cstdint>
#include <memory>
#include <new>
namespace HalMemory {
inline bool oom = false;
using PsramBuffer = std::unique_ptr<uint8_t[]>;
inline PsramBuffer allocatePsram(size_t size) { return PsramBuffer(oom ? nullptr : new (std::nothrow) uint8_t[size]); }
}  // namespace HalMemory
