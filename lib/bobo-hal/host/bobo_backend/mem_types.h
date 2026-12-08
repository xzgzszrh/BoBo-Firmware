// bobo-hal host backend: bobo::mem capability flags, with the numeric values of the ESP32 MALLOC_CAP_* bits
// (so a test stub of esp_heap_caps.h and converted code agree on every flag).
#pragma once

#define BOBO_MEM_CAP_EXEC (1u << 0)
#define BOBO_MEM_CAP_WORD (1u << 1)
#define BOBO_MEM_CAP_BYTE (1u << 2)
#define BOBO_MEM_CAP_DMA (1u << 3)
#define BOBO_MEM_CAP_PSRAM (1u << 10)
#define BOBO_MEM_CAP_INTERNAL (1u << 11)
#define BOBO_MEM_CAP_DEFAULT (1u << 12)
