# arduino_tinyusb (vendored)

USB mass storage ("USB 磁盘") on the Metalio E-Ink 4 Plus, as CrossPoint
upstream ships it (d4e7f035 "USB drive back on", freeink-sdk 814121e). Upstream
links the TinyUSB inside the prebuilt Arduino-ESP32 4.0.0-RC1 libs; the BoBoOS
Plus build compiles Arduino as an ESP-IDF component instead
(`framework = arduino, espidf`), and Arduino's CMakeLists only adds TinyUSB
when a component named `arduino_tinyusb` exists and `CONFIG_TINYUSB_ENABLED=y`.
This is that component, at the versions the prebuilt libs record in
`framework-arduinoespressif32-libs/versions.txt` (platform 61.04.00-RC1):

| part | source | commit |
|---|---|---|
| `CMakeLists.txt`, `Kconfig.projbuild`, `include/tusb_config.h` | espressif/esp32-arduino-lib-builder `components/arduino_tinyusb` | release/v6.1 `8343d0a` |
| `tinyusb/` | hathach/tinyusb (`src/` only, `portable/` cut to `synopsys/dwc2`, plus `LICENSE`) | `b80f1c107d0a33eb3be055f95fe0b3b9d6c0be48` |

The 112 TinyUSB headers in the prebuilt `esp32s31/include/arduino_tinyusb` are
byte-identical (ignoring line endings) to this `tinyusb/src`.

Local changes, all small:

* `CMakeLists.txt`: PRIV_REQUIRES `framework-arduinoespressif32` (the Arduino
  component's name under PlatformIO) instead of `arduino main`; no `hw/bsp`
  include directory.
* `include/tusb_config.h`: `CFG_TUH_ENABLED 0`, and the host settings after it only `#if CFG_TUH_ENABLED` (Arduino's `libraries/USB/src/USBHostHID.cpp` compiles its host code on `CFG_TUH_HID` alone). The host stack is what
  upstream's `scripts/trim_tinyusb.py` deletes from the prebuilt archive.
* `include/tusb_config.h`: `CFG_TUD_DWC2_DMA_ENABLE 1` on the ESP32-S31, as the vendor firmware runs its USB disk (`CONFIG_TINYUSB_MODE_DMA=y`). Upstream's prebuilt library is in slave mode; on the Plus, with Windows as the host, slave mode had the host resetting the drive again and again (paging errors, the volume never usable). The S31 has no L1 cache in front of internal RAM, so no cache maintenance is needed.
* lib-builder's `patches/tinyusb/0001-host-esp32s2s3-lowspeed-hub.diff` is not
  applied: it only touches the host stack (`usbh.c`, `hcd_dwc2.c`).

Which device classes are built is set in `sdkconfig.defaults` (only MSC); the
others compile to empty objects. Upstream's trim keeps exactly tusb, tusb_fifo,
usbd, dcd_dwc2, dwc2_common and msc_device, which is what remains here.
