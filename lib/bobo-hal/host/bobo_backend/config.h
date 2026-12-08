// bobo-hal host backend (PC unit tests under test/): build-wide settings.
//
// On the host every bobo-hal function is an ordinary external function: the interface headers only declare
// them (BOBO_INLINE is empty) and nothing here includes FreeRTOS, ESP-IDF or Arduino headers. A test gets
// the definitions from
//   - lib/bobo-hal/host/bobo_hal_host.cpp: defaults on the C++ standard library (std::thread, std::mutex,
//     std::chrono, malloc). They are weak symbols, so
//   - a test can define any of the functions itself (a fake clock, an allocation that fails on purpose, a
//     task notification it counts); its definition replaces the default at link time.
// Build: -I lib/bobo-hal/include -I lib/bobo-hal/host [lib/bobo-hal/host/bobo_hal_host.cpp].
// Values: Ticks are milliseconds (the firmware runs FreeRTOS at 1 kHz); the capability flags have the
// ESP32 MALLOC_CAP_* values; handles are void* like the FreeRTOS handles most test stubs use.
#pragma once

#define BOBO_HAL_BACKEND_HOST 1

// Board capabilities (include/bobo/hal.h).
#define BOBO_NET_NO_MODEM_SLEEP 0

#define BOBO_INLINE
