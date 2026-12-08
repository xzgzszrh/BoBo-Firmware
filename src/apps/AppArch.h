#pragma once

// Native-app (ELF) architecture of this firmware: the package directory
// (elf/<dir>/app.elf) and the architecture id the store catalog request
// sends as `arch` (app-sdk/docs/API7.md §0, §2). Light apps (Lua) are the same
// package on every chip and do not depend on it.
//
// Reserved ids (API7.md §0, the cloud's app-check ARCHS, SDK pkgcheck.py ARCH_IDS):
//   xtensa-esp32s3   elf/s3        3.97" metalio_eink4
//   riscv-esp32s31   elf/s31       4.7"  metalio_eink4plus
//   armv8m-sf32lb57  elf/sf32lb57  SiFli SF32LB57 (Cortex-M33, Thumb-2 hard-float): app-sdk/build.py --target sf57;
//                                  loaded by RT-Thread dlmodule behind bobo::appabi (bobo-sifli)
// A new chip adds a branch here and a bobo::appabi backend (lib/bobo-hal/include/bobo/appabi.h: archId()/archDir()
// return these same ids); on ESP32 the relocation code stays in lib/elf_loader/src/arch.
#if __has_include(<sdkconfig.h>)
#include <sdkconfig.h>
#endif

namespace apps::arch {

#if defined(CONFIG_IDF_TARGET_ESP32S3) && CONFIG_IDF_TARGET_ESP32S3
inline constexpr const char* kId = "xtensa-esp32s3";
inline constexpr const char* kDir = "s3";
#elif defined(CONFIG_IDF_TARGET_ESP32S31) && CONFIG_IDF_TARGET_ESP32S31
inline constexpr const char* kId = "riscv-esp32s31";
inline constexpr const char* kDir = "s31";
#elif defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
inline constexpr const char* kId = "armv8m-sf32lb57";
inline constexpr const char* kDir = "sf32lb57";
#else
#error "unknown native-app architecture: add it to src/apps/AppArch.h (and the store's ARCHS)"
#endif

}  // namespace apps::arch
