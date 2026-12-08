#pragma once

// Force-included into every source of this library (library.json build.flags).
//
// The Arduino libs' sdkconfig with one value changed. Their USB host stack keeps
// control transfers to 256 bytes, which a UVC camera's configuration descriptor
// outgrows: enumeration stops at "Configuration descriptor larger than control
// transfer max length" (the vendor firmware uses 4096). Every other CONFIG_ value
// stays the one the prebuilt libusb.a was built with. sdkconfig.h is #pragma
// once, so nothing included later defines the value again.
#include <sdkconfig.h>
#include <esp_idf_version.h>

#undef CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE
#define CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE 4096

// The FIFO split the vendor firmware streams this camera with: most of the
// controller's FIFO for IN (receive) instead of periodic OUT. Only hcd_dwc.c
// reads it.
#undef CONFIG_USB_HOST_HW_BUFFER_BIAS_PERIODIC_OUT
#undef CONFIG_USB_HOST_HW_BUFFER_BIAS_BALANCED
#define CONFIG_USB_HOST_HW_BUFFER_BIAS_IN 1

// The sources in idf/ are ESP-IDF v5.5.5's (b774170ff46): built against the
// ESP32-S3 libs of that version only. Another target (the 4.7" Plus, ESP32-S31)
// keeps its own prebuilt stack; an S3 on another IDF version needs that
// version's components/usb here instead.
#if CONFIG_IDF_TARGET_ESP32S3
#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "lib/UsbHostIdf holds ESP-IDF v5.5.5's components/usb: vendor the one of this IDF version"
#endif
#define USB_HOST_IDF_BUILD 1
#else
#define USB_HOST_IDF_BUILD 0
#endif
