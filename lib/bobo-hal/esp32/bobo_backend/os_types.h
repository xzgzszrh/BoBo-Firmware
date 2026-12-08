// bobo-hal ESP32 backend: the types and constants of <bobo/os.h> are the FreeRTOS ones themselves, so
// converted code passes exactly the same values and handles as before.
#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <cstdint>

namespace bobo::os {

using Ticks = TickType_t;
using TaskHandle = TaskHandle_t;
using StaticTask = StaticTask_t;
using StackWord = StackType_t;
using MutexHandle = SemaphoreHandle_t;
using RecursiveMutexHandle = SemaphoreHandle_t;
using SemaphoreHandle = SemaphoreHandle_t;
using QueueHandle = QueueHandle_t;
using IsrYield = BaseType_t;
using StaticMutex = StaticSemaphore_t;
using StaticSemaphore = StaticSemaphore_t;
using StaticQueue = StaticQueue_t;

// Core 0 runs Wi-Fi/lwIP and BoBo's background workers; core 1 runs the Arduino loop and the renderer.
enum class Core : BaseType_t { Any = tskNO_AFFINITY, Background = 0, App = 1 };

inline constexpr Ticks kForever = portMAX_DELAY;
inline constexpr Ticks kNoWait = 0;

// Milliseconds -> ticks, the FreeRTOS macro itself (constant-folded for constant arguments).
BOBO_INLINE constexpr Ticks ms(uint32_t milliseconds) { return pdMS_TO_TICKS(milliseconds); }

}  // namespace bobo::os
