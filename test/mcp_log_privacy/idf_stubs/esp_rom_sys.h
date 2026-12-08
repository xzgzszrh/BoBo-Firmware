#pragma once
// ROM is never used by the audited normal-task Log V1 path in this host test.
#include <stdarg.h>
#ifdef __cplusplus
extern "C" {
#endif
int esp_rom_printf(const char* format, ...);
int esp_rom_vprintf(const char* format, va_list args);
#ifdef __cplusplus
}
#endif
