// bobo-hal: small system services portable code needs (the name proposed for bobo-sifli's
// random64(); more join as later steps need them).
//   crc32_le(crc, buf, len)  CRC-32 over buf, continuing from crc (0 to start). Portable code uses it to tell
//                            whether a buffer changed (GfxRenderer's unchanged-UI-frame skip), so any stable
//                            32-bit CRC will do; ESP32 = the ROM's esp_rom_crc32_le (zlib's crc32 values).
//   restart()                reboot the device now (ESP32 = Arduino ESP.restart(), i.e. esp_restart()).
//   free_heap()              bytes free in the general-purpose heap that new/malloc draw small blocks from, as
//   max_alloc_heap()         Arduino reports it, and the largest block one allocation can get there. Code uses
//                            them to back off before a big allocation (SD fonts). ESP32 = ESP.getFreeHeap() /
//                            ESP.getMaxAllocHeap() (internal RAM); SiFli = the SRAM heap behind malloc.
//   psram_size()             PSRAM size / bytes free / largest block, 0 without PSRAM (ESP.getPsramSize() /
//   free_psram()             getFreePsram() / getMaxAllocPsram(); SiFli: the PSRAM heap)
//   max_alloc_psram()
//   flash_size()             the flash chip's size in bytes (ESP.getFlashChipSize())
//   efuse_mac()              the factory MAC as a 64-bit number (ESP.getEfuseMac(); a stable device id: BoBo derives
//                            the WeRead device name from it - SiFli: a stable per-chip id of the same width)
//   chip_model()             the SoC's name and revision, for About / diagnostics (ESP.getChipModel() /
//   chip_revision()          getChipRevision())
//   (the types are Arduino's, so call sites keep their arithmetic and format strings)
// ESP32 backend: always-inline forwarders, the same calls as before.
#pragma once

#include <bobo/hal.h>

#include <cstddef>
#include <cstdint>

namespace bobo::sys {

BOBO_INLINE uint32_t crc32_le(uint32_t crc, const uint8_t* buf, uint32_t len);
BOBO_INLINE void restart();
BOBO_INLINE uint32_t free_heap();
BOBO_INLINE uint32_t max_alloc_heap();
BOBO_INLINE uint32_t psram_size();
BOBO_INLINE uint32_t free_psram();
BOBO_INLINE uint32_t max_alloc_psram();
BOBO_INLINE uint32_t flash_size();
BOBO_INLINE uint64_t efuse_mac();
BOBO_INLINE const char* chip_model();
BOBO_INLINE uint16_t chip_revision();

}  // namespace bobo::sys

#include <bobo_backend/sys.h>
