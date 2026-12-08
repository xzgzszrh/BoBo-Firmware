// bobo-hal ESP32 backend for <bobo/ota.h>: ESP-IDF app_update (esp_ota_*), always inlined. Included at the end
// of <bobo/ota.h>. The firmware's update paths (OtaUpdater, FirmwareFlasher, SdFirmwareUpdateActivity) use the
// slot-level layer at the end of this file, src/main.cpp calls confirmRunning(); Update / status() / rollback()
// have no ESP32 caller yet.
#pragma once

#include <esp_system.h>

#include <type_traits>

// src/network/OtaBootSwitch.h (the card flasher's otadata switch, ESP32 implementation), declared here so that
// <bobo/ota.h> adds no header a converted file did not include before.
namespace ota_boot {
bool switchTo(const esp_partition_t* dest);
}  // namespace ota_boot

namespace bobo::ota {

BOBO_INLINE Status status() {
  Status s;
  const esp_partition_t* running = esp_ota_get_running_partition();
  const esp_partition_t* boot = esp_ota_get_boot_partition();
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  s.running = detail::slotOf(running);
  s.next = detail::slotOf(boot);
  for (const esp_partition_t* p : {running, other}) {
    esp_ota_img_states_t st;
    if (p && esp_ota_get_state_partition(p, &st) == ESP_OK) s.state[static_cast<int>(detail::slotOf(p))] = st;
  }
  const State o = s.state[static_cast<int>(detail::slotOf(other))];
  s.rolledBack = other && (o == ESP_OTA_IMG_ABORTED || o == ESP_OTA_IMG_INVALID);
  return s;
}

// ESP32: nothing left to do here - today's behaviour, kept: on the S3 (rollback in its
// bootloader) Arduino's initArduino() already marked a PENDING_VERIFY image valid before setup() (BoBo overrides
// neither verifyRollbackLater() nor verifyOta()); the S31 bootloader has no rollback. src/main.cpp's call at the
// end of setup() is the one place a backend with a real trial boot does it (SiFli: PENDING -> VALID, stop the
// trial watchdog). No code on ESP32.
BOBO_INLINE Error confirmRunning() { return kOk; }

BOBO_INLINE Error rollback() {
  const esp_partition_t* other = esp_ota_get_next_update_partition(nullptr);
  return other ? esp_ota_set_boot_partition(other) : kNoTarget;
}

BOBO_INLINE void reboot() { esp_restart(); }

BOBO_INLINE const char* errorName(const Error e) { return esp_err_to_name(e); }

// ---- slot-level layer (types in ota_types.h): each the ESP-IDF call it names, always inlined -------------------
BOBO_INLINE const Partition* nextPartition() { return esp_ota_get_next_update_partition(nullptr); }
BOBO_INLINE const Partition* runningPartition() { return esp_ota_get_running_partition(); }
BOBO_INLINE Error beginWrite(const Partition* p, const size_t imageSize, Handle* h) {
  return esp_ota_begin(p, imageSize, h);
}
BOBO_INLINE Error writeData(const Handle h, const void* data, const size_t len) { return esp_ota_write(h, data, len); }
BOBO_INLINE Error endWrite(const Handle h) { return esp_ota_end(h); }  // verifies the image
BOBO_INLINE Error abortWrite(const Handle h) { return esp_ota_abort(h); }
BOBO_INLINE Error setBootPartition(const Partition* p) { return esp_ota_set_boot_partition(p); }
BOBO_INLINE Error readRaw(const Partition* p, const size_t offset, void* dst, const size_t len) {
  return esp_partition_read(p, offset, dst, len);
}
BOBO_INLINE Error eraseRaw(const Partition* p, const size_t offset, const size_t len) {
  return esp_partition_erase_range(p, offset, len);
}
BOBO_INLINE Error writeRaw(const Partition* p, const size_t offset, const void* src, const size_t len) {
  return esp_partition_write(p, offset, src, len);
}
// The card flasher's switch: a fresh otadata entry selecting p (no esp_image_verify; the caller validated the
// image - FirmwareFlasher::validateImageFile).
BOBO_INLINE bool switchBoot(const Partition* p) { return ::ota_boot::switchTo(p); }

}  // namespace bobo::ota

static_assert(std::is_same_v<bobo::ota::Error, esp_err_t>, "Error is esp_err_t");
static_assert(bobo::ota::kValid == ESP_OTA_IMG_VALID && bobo::ota::kPending == ESP_OTA_IMG_PENDING_VERIFY,
              "states are ESP-IDF's");
