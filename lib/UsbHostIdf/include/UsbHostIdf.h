#pragma once

// lib/UsbHostIdf: ESP-IDF v5.5.5's USB host stack (components/usb at b774170ff46,
// unmodified, in src/idf/) built with CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE
// 4096 instead of the Arduino libs' 256 (src/UsbHostIdfConfig.h). Its objects are
// linked ahead of the prebuilt libusb.a and define every symbol it does, so no
// member of the archive is used. ESP32-S3 builds only; elsewhere it compiles to
// nothing.
//
// Including this header is what links the library (PlatformIO's library finder
// follows #include); the API stays <usb/usb_host.h>.
