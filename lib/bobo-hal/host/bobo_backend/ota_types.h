// bobo-hal host backend: <bobo/ota.h> types for PC unit tests, with the ESP-IDF values. The weak defaults in
// bobo_hal_host.cpp keep two slots in memory and play the bootloader's part on reboot() / host::reset() - the
// rules both device backends implement (the same as ESP-IDF's app rollback): a finished
// update is New and the next boot; booting a New image makes it Pending (on trial); a reset while the running
// image is still Pending marks it Invalid and boots the other slot (rolledBack); confirmRunning() makes it Valid.
#pragma once

#include <cstddef>
#include <cstdint>

namespace bobo::ota {

using Error = int;
inline constexpr Error kOk = 0;
inline constexpr Error kNotConfirmed = 0x150A;  // ESP_ERR_OTA_ROLLBACK_INVALID_STATE
inline constexpr Error kTooBig = 0x104;         // ESP_ERR_INVALID_SIZE
inline constexpr Error kBusy = 0x1502;          // ESP_ERR_OTA_PARTITION_CONFLICT
inline constexpr Error kFlash = 0x6001;         // ESP_ERR_FLASH_OP_FAIL
inline constexpr Error kVerify = 0x1503;        // ESP_ERR_OTA_VALIDATE_FAILED
inline constexpr Error kSequence = 0x102;       // ESP_ERR_INVALID_ARG
inline constexpr Error kNoTarget = 0x105;       // ESP_ERR_NOT_FOUND

enum State : uint32_t { kNew = 0, kPending = 1, kValid = 2, kInvalid = 3, kUnknown = 0xFFFFFFFFu };

struct Status {
  Slot running = Slot::A;
  Slot next = Slot::A;
  State state[2] = {kUnknown, kUnknown};
  bool rolledBack = false;
};

class Update {
 public:
  Update() = default;
  ~Update();
  Update(const Update&) = delete;
  Update& operator=(const Update&) = delete;
  Error begin(size_t imageSize = 0);
  Error write(const void* data, size_t len);
  Error finish();
  void abort();
  Slot target() const;

 private:
  bool open_ = false;
};

namespace host {
// The bootloader's turn: what a reset (power cut, crash, watchdog, reboot()) does with the record.
void reset();
// Back to the factory state: slot A valid and running, B never written.
void factory();
// Bytes written to a slot by the last update, and a checksum of them (tests compare with what they sent).
size_t slotBytes(Slot s);
uint32_t slotCrc(Slot s);
// The next finish() fails verification (a corrupt download); one shot.
void failNextVerify();
// Slot capacity (default 0x7F0000 B, app0/app1 of partitions_bobo.csv); begin(size) above it is kTooBig.
void setCapacity(size_t bytes);
}  // namespace host

}  // namespace bobo::ota
