# Moving BoBoOS from Arduino to plain ESP-IDF

BoBoOS builds with `framework = arduino, espidf`: ESP-IDF 6.1 is the base
framework and Arduino-ESP32 4.0 is one of its components. That gives full
control of `sdkconfig.defaults` today and lets code move off Arduino one
subsystem at a time. The end state is a plain ESP-IDF CMake project with
FreeInk libraries as IDF components.

## Rules for new code

- Hardware and board code uses ESP-IDF drivers directly: `driver/gpio.h`,
  `driver/i2c_master.h`, `driver/ledc.h`, `esp_lcd`/LCD_CAM via EPDiy,
  `driver/sdmmc_host.h`, `esp_sleep.h`, `esp_timer.h`, FreeRTOS primitives.
- No new `Arduino.h`, `Wire`, `SPI`, `WiFi`, `Preferences`, `String` or
  `millis()`/`delay()` uses in new files. Use `esp_timer_get_time()`,
  `vTaskDelay()`, `nvs_flash`/`nvs.h`, `std::string`/fixed buffers.
- Where Arduino still owns a shared resource, borrow its IDF handle instead of
  creating a second driver. Example: `BoardMetalioPlus` adds `i2c_master`
  devices to the bus Arduino `Wire` created (`i2cBusHandle(0)`), so Wire-based
  drivers and IDF drivers serialize on one controller.

## Already ESP-IDF native

| Area | Code |
|---|---|
| Panel (EPDiy on LCD_CAM, AXI-GDMA, RMT) | `freeink-sdk/libs/display/EpdiyS31`, `FreeInkDisplay/src/driver/EpdiyDriver.cpp` |
| Board: I2C devices, TCA9555, TPS65185, rails, keys, power-off | `freeink-sdk/libs/hardware/BoardMetalioPlus` |
| SD card (4-bit SDMMC) | `SDCardManager/src/SdmmcBlockDevice.cpp` |
| Deep sleep / wake | `PowerManager` |
| Fonts partition (mmap) | `lib/hal/HalBuiltinFont.cpp` |
| OTA | `src/network/OtaUpdater.cpp`, `FirmwareFlasher.cpp`, `OtaBootSwitch.cpp` |
| TLS trust store | `esp_crt_bundle` in `WeReadHttpClient.cpp` |

## Remaining Arduino surface, in migration order

1. **Timing and GPIO helpers** (`millis`, `delay`, `pinMode`, `digitalRead`).
   Mechanical: replace with `esp_timer_get_time()/1000`, `vTaskDelay`,
   `gpio_config`/`gpio_get_level`. Touches InputManager, HAL, activities.
2. **I2C peripherals on `Wire`**: InputManager touch (FT6336U), BatteryMonitor
   (BQ27220), Rtc (PCF8563), Imu (SC7A20H). Port each to an
   `i2c_master_dev_handle_t` on `mplus_i2c_bus()`; then create the bus with
   `i2c_new_master_bus()` in BoardMetalioPlus and drop `Wire`.
3. **Frontlight** (`ledcAttach/ledcWrite`): the IDF `ledc_*` path already
   exists behind `FREEINK_FRONTLIGHT_LS`; make it the only path.
4. **NVS** (`Preferences` in BoBoCloud token storage): `nvs_open`/`nvs_get_str`.
5. **Logging transport** (`HWCDC logSerial`): `esp_log` to USB-Serial/JTAG
   via `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG`.
6. **USB drive (MSC)**: implement with `espressif/esp_tinyusb` (high-speed UTMI
   PHY on the S31; drive `ANA_SW` GPIO36 low while exported), replacing the
   Arduino `USBMSC` wrapper. Currently disabled on this board
   (`FREEINK_CAP_USB_MSC=0`).
7. **Networking**: `WiFi` (station management, events) to `esp_wifi` +
   `esp_netif`; `WebServer`/`WebSockets` to `esp_http_server` (which has
   WebSocket support); HTTP client code to `esp_http_client`.
8. **Libraries**: SdFat keeps working over the block-device interface; PNGdec,
   JPEGDEC, ArduinoJson and miniz are framework-neutral. wolfSSL can move to
   the `wolfssl/wolfssl` IDF component.
9. **Build**: convert `platformio.ini` lib_deps into IDF components
   (`idf_component.yml` per FreeInk library), drop `framework = arduino`, and
   replace `setup()/loop()` with `app_main()` running the activity loop task.

Each step builds and runs on its own; none needs a flag day.

## Flash budget

The 16 MB flash holds two 6.25 MB OTA slots, the 3.4 MB built-in system font
(`fonts` partition, 97% full) and a coredump area, so the slots cannot grow
without giving up A/B OTA. Measured on this toolchain:

| Build | App image |
|---|---|
| `-O2` (`CONFIG_COMPILER_OPTIMIZATION_PERF`) | 7.90 MB (does not fit) |
| `-Os`, all UI fonts uncompressed | 6.54 MB (99.9%) |
| `-Os`, `bobo_ui_15` compressed | about 6.15 MB |

The three built-in UI bitmap fonts are the largest single item (about 1.6 MB
together); `scripts/generate_system_fonts.py --compress-sizes` picks which
sizes ship as DEFLATE groups. Hot paths that need `-O2` (EPDiy LUT
expansion, glyph blitting) can opt in per file with
`__attribute__((optimize("O2")))` or a per-library `build.flags` entry, without
growing the whole image. Dropping Arduino `WiFi`/`WebServer` and
one of the two TLS stacks (mbedTLS for IDF, wolfSSL for the app) are the next
large wins.
