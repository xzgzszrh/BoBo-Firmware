// bobo-hal ESP32 backend for <bobo/sys.h>: the ROM CRC and Arduino's ESP.restart(), always inlined.
#pragma once

#include <Esp.h>
#include <esp_rom_crc.h>

namespace bobo::sys {

BOBO_INLINE uint32_t crc32_le(const uint32_t crc, const uint8_t* buf, const uint32_t len) {
  return esp_rom_crc32_le(crc, buf, len);
}
BOBO_INLINE void restart() { ESP.restart(); }
BOBO_INLINE uint32_t free_heap() { return ESP.getFreeHeap(); }
BOBO_INLINE uint32_t max_alloc_heap() { return ESP.getMaxAllocHeap(); }
BOBO_INLINE uint32_t psram_size() { return ESP.getPsramSize(); }
BOBO_INLINE uint32_t free_psram() { return ESP.getFreePsram(); }
BOBO_INLINE uint32_t max_alloc_psram() { return ESP.getMaxAllocPsram(); }
BOBO_INLINE uint32_t flash_size() { return ESP.getFlashChipSize(); }
BOBO_INLINE uint64_t efuse_mac() { return ESP.getEfuseMac(); }
BOBO_INLINE const char* chip_model() { return ESP.getChipModel(); }
BOBO_INLINE uint16_t chip_revision() { return ESP.getChipRevision(); }

}  // namespace bobo::sys
