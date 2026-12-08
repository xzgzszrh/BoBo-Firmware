// bobo-hal host backend for <bobo/usb.h> (PC unit tests). The drive forwards to bobo::storage's USB-drive
// functions, i.e. to the test's own HalStorage stub, as templates (like the host storage backend): a stub only needs
// the members its code under test calls, and the enumerators of its UsbDriveState only when hostConnected() is
// used. The console's "host connected" is a flag the test sets (host::consoleHost()).
#pragma once

#include <bobo/storage.h>

namespace bobo::usb {

using DriveState = storage::UsbDriveState;

namespace host {
inline bool& consoleHost() {
  static bool connected = false;
  return connected;
}
}  // namespace host

template <class D = void>
inline bool start(Function f) {
  if (f == Function::MassStorageSd) return storage::beginUsbDrive<D>();
  return f == Function::CdcConsole;
}

template <class D = void>
inline void stop(Function f) {
  if (f == Function::MassStorageSd) storage::endUsbDrive<D>();
}

template <class D = void>
inline DriveState driveState() {
  return storage::usbDriveState<D>();
}
template <class D = void>
inline bool disconnectHost() {
  return storage::disconnectUsbDriveHost<D>();
}
template <class D = void>
inline bool hostSuspended() {
  return storage::usbDriveHostSuspended<D>();
}

template <class D = void>
inline bool hostConnected(Function f) {
  if (f == Function::CdcConsole) return host::consoleHost();
  if (f != Function::MassStorageSd) return false;
  using State = decltype(storage::usbDriveState<D>());
  return storage::usbDriveState<D>() == State::Connected;
}

}  // namespace bobo::usb
