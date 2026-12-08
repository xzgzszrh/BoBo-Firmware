// bobo-hal host backend: types and constants of <bobo/os.h> on the PC (see config.h).
#pragma once

#include <cstdint>

namespace bobo::os {

// The firmware's scheduler runs at 1 kHz, so one tick is one millisecond here too.
using Ticks = uint32_t;
// Opaque handles, all void* (as the FreeRTOS handles are in most test stubs; on ESP32 they ARE the
// FreeRTOS handles, so code may hand a bobo handle to a FreeRTOS call it still makes natively).
using TaskHandle = void*;
using MutexHandle = void*;
using RecursiveMutexHandle = void*;
using SemaphoreHandle = void*;
using QueueHandle = void*;
using IsrYield = int;
using StackWord = uint8_t;
struct StaticTask {
  alignas(16) unsigned char opaque[64];
};
// Storage for the *_create_static() calls (the host allocates its own objects and ignores these).
struct StaticMutex {
  alignas(8) unsigned char opaque[16];
};
struct StaticSemaphore {
  alignas(8) unsigned char opaque[16];
};
struct StaticQueue {
  alignas(8) unsigned char opaque[16];
};

enum class Core : int { Any = 0x7fffffff, Background = 0, App = 1 };

inline constexpr Ticks kForever = 0xffffffffu;
inline constexpr Ticks kNoWait = 0;

constexpr Ticks ms(uint32_t milliseconds) { return milliseconds; }

}  // namespace bobo::os
