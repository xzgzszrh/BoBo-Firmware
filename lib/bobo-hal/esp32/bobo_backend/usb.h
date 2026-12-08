// bobo-hal ESP32 backend for <bobo/usb.h>: the drive is HalStorage's TinyUSB mass-storage session (the calls
// bobo::storage's USB-drive functions make), the console the chip's USB-Serial-JTAG. Always inlined; included at the
// end of <bobo/usb.h>.
#pragma once

#include <bobo/storage.h>
#include <driver/usb_serial_jtag.h>

namespace bobo::usb {

using DriveState = storage::UsbDriveState;

BOBO_INLINE bool start(Function f) {
  switch (f) {
    case Function::MassStorageSd:
      return storage::beginUsbDrive();
    case Function::CdcConsole:
      return true;  // always on (HWCDC on the USB-Serial-JTAG port)
    default:
      return false;
  }
}

BOBO_INLINE void stop(Function f) {
  if (f == Function::MassStorageSd) storage::endUsbDrive();
}

BOBO_INLINE DriveState driveState() { return storage::usbDriveState(); }
BOBO_INLINE bool disconnectHost() { return storage::disconnectUsbDriveHost(); }
BOBO_INLINE bool hostSuspended() { return storage::usbDriveHostSuspended(); }

BOBO_INLINE bool hostConnected(Function f) {
  switch (f) {
    case Function::MassStorageSd:
      return storage::usbDriveState() == DriveState::Connected;
    case Function::CdcConsole:
      return usb_serial_jtag_is_connected();
    default:
      return false;
  }
}

}  // namespace bobo::usb
