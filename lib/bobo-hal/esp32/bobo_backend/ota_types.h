// bobo-hal ESP32 backend: <bobo/ota.h> types and values are ESP-IDF app_update's own: Error = esp_err_t,
// State = esp_ota_img_states_t, Update = the esp_ota handle plus its target partition.
#pragma once

#include <esp_err.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <spi_flash_mmap.h>

namespace bobo::ota {

using Error = ::esp_err_t;
inline constexpr Error kOk = ESP_OK;
inline constexpr Error kNotConfirmed = ESP_ERR_OTA_ROLLBACK_INVALID_STATE;  // esp_ota_begin while PENDING_VERIFY
inline constexpr Error kTooBig = ESP_ERR_INVALID_SIZE;                      // esp_ota_begin: image > partition
inline constexpr Error kBusy = ESP_ERR_OTA_PARTITION_CONFLICT;              // target is the running partition
inline constexpr Error kFlash = ESP_ERR_FLASH_OP_FAIL;
inline constexpr Error kVerify = ESP_ERR_OTA_VALIDATE_FAILED;               // esp_ota_end / set_boot_partition
inline constexpr Error kSequence = ESP_ERR_INVALID_ARG;                     // unknown handle, no begin()
inline constexpr Error kNoTarget = ESP_ERR_NOT_FOUND;                       // no next OTA partition

using State = ::esp_ota_img_states_t;
inline constexpr State kNew = ESP_OTA_IMG_NEW;
inline constexpr State kPending = ESP_OTA_IMG_PENDING_VERIFY;
inline constexpr State kValid = ESP_OTA_IMG_VALID;
inline constexpr State kInvalid = ESP_OTA_IMG_INVALID;
inline constexpr State kUnknown = ESP_OTA_IMG_UNDEFINED;

// The slot-level layer under Update (BoBo's own update paths: OtaUpdater streams through beginWrite/writeData/
// endWrite/setBootPartition; the card flasher writes the slot raw and switches the boot record itself). A Partition
// is a slot (ESP32: esp_partition_t - the call sites read label, address, size), a Handle an open esp_ota write.
using Partition = ::esp_partition_t;
using Handle = ::esp_ota_handle_t;
inline constexpr size_t kSizeUnknown = OTA_SIZE_UNKNOWN;  // beginWrite: erase the whole slot
inline constexpr size_t kEraseUnit = SPI_FLASH_SEC_SIZE;  // eraseRaw granularity (4 KiB)

struct Status {
  Slot running = Slot::A;
  Slot next = Slot::A;
  State state[2] = {kUnknown, kUnknown};
  bool rolledBack = false;  // the other slot was aborted/invalidated (ESP-IDF rollback); S31: never set
};

namespace detail {
// app partition -> slot: ota_0 is A, ota_1 is B (partitions_bobo.csv)
BOBO_INLINE Slot slotOf(const esp_partition_t* p) {
  return p && p->subtype == ESP_PARTITION_SUBTYPE_APP_OTA_1 ? Slot::B : Slot::A;
}
}  // namespace detail

class Update {
 public:
  Update() = default;
  Update(const Update&) = delete;
  Update& operator=(const Update&) = delete;

  // imageSize 0: unknown (OTA_SIZE_UNKNOWN, the whole partition is erased).
  BOBO_INLINE Error begin(const size_t imageSize = 0) {
    part_ = esp_ota_get_next_update_partition(nullptr);
    if (!part_) return kNoTarget;
    return esp_ota_begin(part_, imageSize ? imageSize : OTA_SIZE_UNKNOWN, &handle_);
  }
  BOBO_INLINE Error write(const void* data, const size_t len) { return esp_ota_write(handle_, data, len); }
  // esp_ota_end releases the handle whatever it returns; a failed finish() needs no abort().
  BOBO_INLINE Error finish() {
    const Error e = esp_ota_end(handle_);
    if (e != ESP_OK) return e;
    return esp_ota_set_boot_partition(part_);
  }
  BOBO_INLINE void abort() { esp_ota_abort(handle_); }
  BOBO_INLINE Slot target() const { return detail::slotOf(part_); }
  // ESP32 only: the partition being written (FirmwareFlasher-style raw access, size checks).
  const esp_partition_t* partition() const { return part_; }

 private:
  esp_ota_handle_t handle_ = 0;
  const esp_partition_t* part_ = nullptr;
};

}  // namespace bobo::ota
