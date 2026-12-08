# Camera

Some units carry a camera for photos on 闪念胶囊 and in 瞬间. Nothing camera-related runs on a unit
without one: the first probe stores the answer in NVS (`camera/present`), and `camera::present()`
gates every page that offers a photo.

| Board | Camera | State |
|---|---|---|
| 3.97" Metalio E-Ink 4 (ESP32-S3) | optional USB UVC camera behind the only USB port | done (`src/camera/UvcCamera.cpp`) |
| 4.7" Plus (ESP32-S31) | optional GC2145 on the DVP port | to do, see [Plus backend](#plus-backend-to-do) |

## Code

- `src/camera/Camera.{h,cpp}`: the API pages use (`present()`, `probe()`, `probeIfUnknown()`,
  `capture()`, `busy()`, and the live view: `liveStart()`, `liveSeq()`, `liveFrame()`, `liveShot()`,
  `liveStop()`), the NVS flag, `/.bobo/camera.log`, test mode (`CAM:FAKE`) and the serial
  commands.
- `src/camera/CameraBackend.h`: the seam a board's driver implements: `backend::supported()`,
  `backend::run(jpeg, shot)` (one session: power, wait for the camera, optionally one JPEG, release
  everything) and the live view (`liveBegin()` .. `liveEnd()`).
- `src/camera/UvcCamera.cpp`: the 3.97" backend.
- `src/camera/CameraPreview.cpp`: `camera::ui::drawJpeg()`, a frame on the panel (luma only, levels
  stretched, a 4x4 ordered dither).
- Users: the photo prompt after a capsule recording (`CapsuleRecordActivity` →
  `CapsulePhotoActivity`), 胶囊仓's detail page (`CapsuleDetailActivity`), 瞬间 (`src/moments`,
  `src/activities/moments`). Photos upload through the capsule queue (`POST
  /api/device/v1/planner/capture-image`).

## A 3.97" capture

1. The charger's OTG boost powers the camera (`HalCharger::setOtg`), and the TCA9555's P0.0 turns the
   FSUSB42 switch to the camera side (`PIN_USB_MUX` in the SDK's `MetalioEInk4Board.h`; high = the
   USB-C connector, low = the camera).
2. USB-Serial-JTAG gives up the internal PHY (the console is gone for the session), then the USB host
   (`usb_host_install` with an enumeration filter callback), root-port power and `usb_host_uvc`.
3. The camera enumerates in about 0.6 s. The stream opens in the smallest MJPEG mode of at least
   320x240 (`CAM:MODE:<width>` asks for another one). After a 1.5 s warm-up, the first frame that is
   not flat is kept (a black frame compresses below pixels / 24 bytes); by 4 s the largest one is.
4. Everything is released, the PHY goes back to the console, P0.0 high, the boost off. A deadline
   timer restarts the chip if a step hangs; the boot code (`ensureBooted()` in
   `MetalioEInk4Board.h`) hands the PHY back to the console after such a restart or a panic.

The camera tested so far is 32e6:5841 (MJPEG 640x480, 640x360, 320x240, about 13 fps).

## The live view

The photo page (`CapsulePhotoActivity`, also 瞬间's) shows the camera's picture while you aim:

- `liveBegin()` is a capture session's bring-up (steps 1-3) with the stream left running. The UVC
  driver's task copies every whole JPEG into one slot (`onLiveFrame`, a try-lock: a frame that meets
  a reader is dropped, the next follows within ~80 ms) and gives the buffer back at once. The
  deadline timer covers the bring-up and the teardown only; nothing waits on the USB host while it
  streams.
- The page renders the newest frame whenever the panel is free (`kLiveGapMs`): decode with JPEGDEC
  (luma only), stretch its levels (1% clipped at each end), scale to the photo area and dither with a
  4x4 Bayer matrix, which stays stable between frames, so a fast refresh flips few pixels. The
  panel's fast refresh (~0.5 s) sets the pace: about 1.5 pictures a second.
- The shutter (the AI key, the round button or a tap on the picture) keeps the newest frame that is
  not flat (`liveTake()`, waiting while auto exposure settles), stops the camera and shows it for
  用这张 / 重拍. A minute without input pauses the view (the camera off; a tap goes on). Back, sleep
  and power-off stop the camera (`enterDeepSleep()` calls `liveStop()`: a power-off never runs the
  page's `onExit()`).
- The console is gone while the view runs, as during a capture. The charger leaves the boost alone
  meanwhile (`charger::service()` skips while OTG is on).
- `CAM:FAKE:on` plays `/.bobo/camera-test.jpg` as a new frame every second (the console stays);
  `CAM:LIVE:<ms>` streams without the page, takes a shot and reports how many frames came.

### Why `lib/UsbHostIdf`

The Arduino libs (ESP-IDF v5.5.5) ship a prebuilt USB host built with
`CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE 256`. A UVC camera's configuration descriptor is longer,
so enumeration stops at "Configuration descriptor larger than control transfer max length".
`lib/UsbHostIdf` builds IDF v5.5.5's `components/usb` (unmodified, b774170ff46) with 4096 and the IN
FIFO bias, the vendor firmware's values; its objects replace `libusb.a` at link time.
`UvcCamera.cpp` includes `<UsbHostIdf.h>` so that PlatformIO links the library at all.

The library is tied to IDF 5.5.5: on an S3 with another IDF version it stops the build with an
`#error`. When the Arduino libs move on, vendor that version's `components/usb` instead.

The libs are also built with `CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK`; without a callback every
enumeration is cancelled at SELECT_CONFIG, so `UvcCamera.cpp` installs one that takes every device in
its first configuration.

## Serial commands

- `CAM:PROBE`, `CAM:SHOT` (writes `/.bobo/camera-test.jpg`), `CAM:LOG` (the session log),
  `CAM:MODE:<width>`, `CAM:FAKE:on|off` (present, and captures and the live view use the test
  picture), `CAM:LIVE:<ms>` (the live view without the page; the shot is written like `CAM:SHOT`'s).
- `CAM:PROMPT:<name>`, `CAM:PAGE:<name>`: the capsule photo prompt or the photo page for a recording.
- `GO_MOMENTS`, `MOMENTS:FAKE | PHOTO:<id> | VOICE:<id>:<seconds> | SEND:<id> | LIST | OPEN:<id>`.

## Plus backend (to do)

A second backend file compiled for `FREEINK_DEVICE_METALIO_EINK4PLUS`, implementing
`backend::supported()` and `backend::run()`. The vendor firmware's
`main/boards/common/camera/dvp_camera.cc` (with `gc2145_vga_settings.h`) is the reference:

- **Sensor:** GC2145 at SCCB address 0x3C on I2C1 (GPIO 0 / 1, shared: take the bus lock). Select
  page 0 (`0xFE = 0x00`); the ID is `0x2145` in registers 0xF0 / 0xF1.
- **Power and reset:** P05 of the expander (`EPD_IO_CAM_SCR_EN`, camera and screen power, active high)
  and the reset line shared with the touch panel. The vendor wraps both in a camera lease
  (`epd_board_metalio_eink4_plus_camera_acquire / release`).
- **DVP:** LCD_CAM through `esp_cam_new_dvp_ctlr`: D0..D7 = GPIO 46..53, PCLK 54, MCLK 55 (20 MHz XCLK
  from LCD_CAM), VSYNC 56, HREF 57; RGB565, 640x480. Start the controller (and so MCLK) before any
  SCCB access.
- **Sensor setup:** the VGA register table (it starts with a soft reset and a 16 ms wait); stream on
  with `0xF2 = 0x0F`, off with `0xFE = 0x00, 0xF2 = 0x00`.
- **Frames:** skip 8 warm-up frames, then keep one 640x480 frame (614,400 bytes, a DMA-capable PSRAM
  buffer). The sensor sends the high byte first (RGB565X): swap the bytes, then the hardware JPEG
  encoder (RGB565 in, YUV420, quality 80).
- **Sharing:** LCD_CAM and PSRAM DMA are shared with the e-paper panel; no capture during a panel
  refresh (the vendor uses an `EpdFlashGuard` for this).
- The Plus has no USB switch and no console handover.
