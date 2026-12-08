// bobo-hal ESP32 backend: bobo::mem capability flags are the ESP-IDF MALLOC_CAP_* bits themselves.
#pragma once

#include <esp_heap_caps.h>

#define BOBO_MEM_CAP_INTERNAL MALLOC_CAP_INTERNAL
#define BOBO_MEM_CAP_PSRAM MALLOC_CAP_SPIRAM
#define BOBO_MEM_CAP_DMA MALLOC_CAP_DMA
// ESP-IDF 6.x defines MALLOC_CAP_EXEC only with CONFIG_HEAP_HAS_EXEC_HEAP (ESP32-S31: not set). Without an
// executable heap no allocation can satisfy Exec, which is what MALLOC_CAP_INVALID asks for.
#ifdef MALLOC_CAP_EXEC
#define BOBO_MEM_CAP_EXEC MALLOC_CAP_EXEC
#else
#define BOBO_MEM_CAP_EXEC static_cast<uint32_t>(MALLOC_CAP_INVALID)  // (1<<31) is a negative int
#endif
#define BOBO_MEM_CAP_BYTE MALLOC_CAP_8BIT
#define BOBO_MEM_CAP_WORD MALLOC_CAP_32BIT
#define BOBO_MEM_CAP_DEFAULT MALLOC_CAP_DEFAULT
