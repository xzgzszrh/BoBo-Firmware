// bobo-hal: the USB device port - the card as a USB drive, the console.
// The SiFli backend implements the same contract.
//
//   Function          None, MassStorageSd (the TF card as a USB mass-storage device), CdcConsole (the serial console)
//   start(f)          MassStorageSd: hands the card to the USB host. Detaches BoBo's file system first: finish all
//                     file work before, and reboot after stop() (UsbDriveActivity does both). False when the card
//                     or the USB stack could not be started. CdcConsole: the console is always on where it exists;
//                     true there.
//   stop(f)           MassStorageSd: ends the session (soft-disconnects the host first). The caller reboots after.
//   driveState()      DriveState of the drive session: Unsupported (no session / not available), WaitingForHost,
//                     Connected (the host mounted it), Ejected (the host ejected it), Disconnected (cable pulled
//                     during the session), IoError
//   disconnectHost()  asks the host to let go (soft disconnect) while keeping the session
//   hostSuspended()   the host suspended the bus (e.g. the PC sleeps) while connected
//   hostConnected(f)  a host is using that function now: MassStorageSd - driveState() is Connected; CdcConsole - a
//                     terminal has the console open (ESP32: the USB-Serial-JTAG port sees the host's SOF frames)
//
// VBUS (cable plugged / charging) stays in bobo::input (isUsbConnected(), Kind::Usb events): it is an input and a
// wake source there; nothing here duplicates it. USB host mode (the UVC camera, lib/UsbHostIdf) is not part of this
// interface (deferred).
//
// ESP32: the drive is freeink::UsbMassStorage (TinyUSB MSC over SdFat's block device) behind HalStorage, the same
// HalStorage calls bobo::storage's USB-drive functions make (kept there for existing callers); the console is the
// chip's USB-Serial-JTAG (HWCDC). Every function is that call, inlined; with a constant Function argument the
// switch folds away.
#pragma once

#include <bobo/hal.h>

#include <cstdint>

namespace bobo::usb {

enum class Function : uint8_t { None, MassStorageSd, CdcConsole };

}  // namespace bobo::usb

#include <bobo_backend/usb.h>
