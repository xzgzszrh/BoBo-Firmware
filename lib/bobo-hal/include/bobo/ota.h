// bobo-hal: A/B firmware update with automatic rollback.
//
// One update flow for both chips and for both sources:
//
//   Update u;                         // the inactive slot is the target (two equal slots, A and B)
//   u.begin(size);                    // 0 = size unknown; erases/opens the target
//   u.write(chunk, n) ...             // in order - from the HTTPS stream (cloud OTA) or from a file on the card
//   u.finish();                       // verifies, marks it New, makes it the next boot
//   reboot();
//   -> the new image boots once on trial; after a healthy start (home screen up, storage mounted) BoBo calls
//      confirmRunning(). A reset before that (crash, watchdog, power cut) boots the previous slot again and
//      status().rolledBack tells the old image that the update failed.
//
// The package is the slot image itself (ESP32 firmware.bin; SiFli make_slot_image.py output - HCPU code,
// resources, waveforms and the ACPU image in one, valid in either slot). An earlier draft's Part{App, Resources,
// Coproc, Waveform} is gone for that reason. BoBo's own checks stay above this interface and run before
// finish(): the cloud's SHA-256 (OtaUpdater), chip id and board tag (FirmwareBoardTag), the image walk of a card
// update (FirmwareFlasher::validateImageFile).
//
// Types and values (from the backend, <bobo_backend/ota.h>, untranslated):
//   Error    kOk, kNotConfirmed (begin() while the running image is still on trial), kTooBig, kBusy (another
//            update open), kFlash (erase/program/record write failed), kVerify (image check failed),
//            kSequence (write/finish without begin, size mismatch), kNoTarget (no inactive slot / rollback target
//            not valid); a backend may return other codes of the same type. errorName(e) for logs.
//   State    kNew, kPending (on trial), kValid, kInvalid, kUnknown (no record / not tracked)
//   Status   running, next (Slot); state[2] (State, indexed by Slot); rolledBack
//   Update   begin(imageSize), write(data, len), finish(), abort() (the target stays unbootable), target()
//
// Slot-level layer (defined by the backend; what BoBo's update paths call today):
//   Partition (a slot: label, address, size), Handle (an open write), kSizeUnknown, kEraseUnit
//   nextPartition(), runningPartition()                       the inactive / the running slot
//   beginWrite(p, size, &h), writeData(h, data, len), endWrite(h) (verifies), abortWrite(h), setBootPartition(p)
//                                                              - OtaUpdater (cloud OTA, streamed)
//   readRaw(p, off, dst, len), eraseRaw(p, off, len), writeRaw(p, off, src, len), switchBoot(p)
//                                                              - FirmwareFlasher (card update: raw slot write, then
//                                                                the boot record switched without image verify)
//   ESP32: esp_ota_* / esp_partition_* / ota_boot::switchTo. SiFli: the slot of the M3 layout (A 0x12040000,
//   B 0x12800000), 64 KiB erase, the record at 0x12FF0000 (switchBoot = record NEW + boot = p).
// confirmRunning() is called once, at the end of setup() (src/main.cpp): the image came up. ESP32: no code
// (initArduino() confirms before setup() on the S3; no rollback on the S31). SiFli: PENDING -> VALID.
//
// Backends
//   | bobo::ota          | ESP32 (ESP-IDF app_update, esp_ota_*)                 | SiFli (bobo-sifli hal/sifli/ota.cpp)       |
//   |--------------------|-------------------------------------------------------|---------------------------------------------|
//   | Update::begin      | esp_ota_get_next_update_partition + esp_ota_begin     | record target INVALID, then erase; alias    |
//   |                    |                                                       | probe when the target is A (running from B) |
//   | Update::write      | esp_ota_write                                         | 64 KiB erase + program, running CRC-32      |
//   | Update::finish     | esp_ota_end (image verify) + esp_ota_set_boot_partition| slot B: read-back CRC; record NEW + boot    |
//   | Update::abort      | esp_ota_abort                                         | target stays INVALID                        |
//   | confirmRunning     | no code: initArduino() did it before setup() (S3)     | markValid(): PENDING -> VALID, stop the     |
//   |                    |                                                       | bootloader's trial IWDT (~23 s)             |
//   | status             | esp_ota_get_running/boot/state_partition              | the otadata record at 0x12FF0000 + MPI2     |
//   |                    |                                                       | alias register                              |
//   | rollback           | esp_ota_set_boot_partition(other slot)                | record boot = other (must be VALID)         |
//   | reboot             | esp_restart                                           | rt_hw_cpu_reset                             |
//   | trial / rollback   | S3: the bootloader has rollback (prebuilt sdkconfig), | patched bootloader: NEW -> CRC -> PENDING   |
//   | today              | but Arduino's initArduino() confirms every image at    | (IWDT on); PENDING at the next reset ->     |
//   |                    | boot (verifyRollbackLater() weak = false), so only a   | INVALID, boot the other slot; 200/200 power |
//   |                    | crash before setup() rolls back. S31: rollback off in  | cut trials                                  |
//   |                    | its bootloader. The card update (FirmwareFlasher)     |                                             |
//   |                    | writes the slot raw and switches otadata itself        |                                             |
//   |                    | (ota_boot::switchTo, state NEW, no esp_image_verify).  |                                             |
// Confirming late on ESP32 too (define verifyRollbackLater() on the S3) and moving the card update onto Update
// would change behaviour: not done (ESP32 is kept as it is). Bootloaders are never updated over the air, so a
// device keeps the rollback behaviour of the bootloader it shipped with.
// The wrappers add no allocation, copy or lock of their own; Update holds only
// what the backend's handle needs (ESP32: the esp_ota handle and the target partition).
#pragma once

#include <bobo/hal.h>

#include <cstddef>
#include <cstdint>

namespace bobo::ota {

enum class Slot : uint8_t { A = 0, B = 1 };

}  // namespace bobo::ota

#include <bobo_backend/ota_types.h>

namespace bobo::ota {

BOBO_INLINE Status status();
// The running image is healthy: ends its trial (no write when it is already valid).
BOBO_INLINE Error confirmRunning();
// The next boot runs the other slot (it must hold a valid image); the caller reboots.
BOBO_INLINE Error rollback();
BOBO_INLINE void reboot();
BOBO_INLINE const char* errorName(Error e);

}  // namespace bobo::ota

#include <bobo_backend/ota.h>
