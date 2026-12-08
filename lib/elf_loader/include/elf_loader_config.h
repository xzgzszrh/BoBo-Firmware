#pragma once

// Kconfig values of the upstream component (this build has no Kconfig for
// it), force-included into every loader source by library.json.
#include "sdkconfig.h"

// Component version (cmake_utilities generates these upstream).
#define ELF_LOADER_VER_MAJOR 1
#define ELF_LOADER_VER_MINOR 3
#define ELF_LOADER_VER_PATCH 5

#define CONFIG_ELF_LOADER 1
// Apps run from PSRAM: internal RAM is too scarce, and on the S31 DRAM is not
// executable (PMP IDRAM split).
#define CONFIG_ELF_LOADER_LOAD_PSRAM 1
#define CONFIG_ELF_LOADER_NUMBER_SYMBOLS 4

#if CONFIG_IDF_TARGET_ESP32S3
// Data and instruction buses see PSRAM at addresses a fixed offset apart.
#define CONFIG_ELF_LOADER_BUS_ADDRESS_MIRROR 1
#define CONFIG_ELF_LOADER_CACHE_OFFSET 1
#elif CONFIG_IDF_TARGET_ESP32S31
// No mirror: left undefined like a Kconfig "n" (the sources test it with both
// #if and #ifdef).
#else
#error "BoBo ELF apps support the ESP32-S3 and ESP32-S31 only"
#endif

// The symbol tables of upstream esp_elf_symbol.c are not built: the firmware
// exports its own host API through elf_find_sym_default (src/apps/ElfHostApi.cpp).
