// The 3.97" Metalio E-Ink 4's optional USB UVC camera (vendor:
// main/boards/common/camera/usb_uvc_still.cc and uvc_still_camera.cc).
//
// The camera hangs off the only USB port: GPIO19/20 and the internal FS PHY,
// shared with USB-Serial-JTAG (the console) and the USB drive. P0.0 of the
// TCA9555 switches the FSUSB42 in front of it (low = camera, high = USB-C
// connector) and the charger's OTG boost powers the camera's VBUS. A session
// takes the port from the console and gives everything back before it returns:
//   boost on, switch to the camera, PHY to USB-OTG, USB host + UVC driver
//   (espressif/usb_host_uvc, prebuilt in the Arduino core), wait for the camera,
//   [stream the smallest MJPEG mode >= 320x240, keep the third frame], close the
//   stream, switch back to the connector (the camera's unplug: the host frees
//   it), boost off, UVC driver and USB host uninstalled, PHY to USB-Serial-JTAG.
// A step that hangs past kDeadlineUs restarts the chip (the boot puts P0.0, the
// boost and the PHY back: MetalioEInk4Board.h, HalCharger).
// The live view (liveBegin() .. liveEnd()) is the same session with the stream
// left running between them: every whole frame is copied into a slot as it
// comes, readers take the newest; the deadline only covers the bring-up and the
// teardown, nothing waits on the host while it streams.
#include "CameraBackend.h"
#include <bobo/time.h>
#if CAMERA_UVC_BACKEND

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <BoardConfig.h>
#include <HalCharger.h>
#include <UsbHostIdf.h>  // links lib/UsbHostIdf: the USB host stack with 4096-byte control transfers
#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <hal/usb_serial_jtag_ll.h>
#include <usb/usb_host.h>
#include <usb/uvc_host.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace camera::backend {
namespace {

// The session's budget, counted from its start.
constexpr uint32_t kConnectMs = 8000;   // camera power-up and enumeration
constexpr uint32_t kFrameByMs = 11000;  // the frame wait ends here
constexpr uint32_t kGoneMs = 1500;      // the host frees the camera once it is switched away
constexpr uint64_t kDeadlineUs = 13500ULL * 1000;
constexpr uint32_t kMuxSettleMs = 80;
constexpr uint32_t kOpenMs = 2000;
constexpr int kWarmupFrames = 2;
// The camera powers up with the shot: its first frames are black until auto
// exposure settles. Frames this soon after the stream starts are skipped; then
// the first that is not flat is kept (a flat frame compresses below
// pixels / kFlatBytesDiv bytes), or by kSettleMaxMs the largest one seen (a dark
// scene).
constexpr uint32_t kWarmupMs = 1500;
constexpr uint32_t kSettleMaxMs = 4000;
constexpr uint32_t kFlatBytesDiv = 24;
// The smallest MJPEG mode with at least this many pixels is used: 320x240 by
// default, as the vendor's still capture; CAM:MODE:<width> asks for <width> at 4:3.
std::atomic<uint32_t> preferredPixels{320 * 240};
constexpr int kFrameBuffers = 2;
constexpr UBaseType_t kLibPriority = 15;  // the UVC driver's task runs one above it
constexpr BaseType_t kCore = 1;           // with the loop: the USB interrupt goes there too
constexpr uint32_t kListEveryMs = 500;    // the enumerated-device list is read this often

std::atomic<bool> connected{false};
std::atomic<uint8_t> devAddr{0};
std::atomic<uint8_t> streamIndex{0};
std::atomic<uint32_t> modeCount{0};
std::atomic<bool> libStop{false};
std::atomic<bool> libDone{true};
std::atomic<uint32_t> transferErrors{0};
std::atomic<uint32_t> overflows{0};
std::atomic<uint32_t> underflows{0};
QueueHandle_t frames = nullptr;
esp_timer_handle_t deadline = nullptr;
// Lines from other tasks (the IDF log, the enumeration filter) wait here for the
// session's own task to write them to camera.log. The console is gone meanwhile.
constexpr size_t kLineBytes = 120;
constexpr UBaseType_t kLineSlots = 16;
QueueHandle_t lines = nullptr;
vprintf_like_t consoleLog = nullptr;

struct Mode {
  uint16_t w = 0;
  uint16_t h = 0;
  uint32_t pixels() const { return static_cast<uint32_t>(w) * h; }
};

// USB-Serial-JTAG gets the internal PHY and the pads back: the console.
void phyToConsole() {
  usb_serial_jtag_ll_phy_enable_external(false);
  usb_serial_jtag_ll_phy_enable_pad(true);
}

void onDeadline(void*) {
  phyToConsole();
  esp_restart();
}

void selectCamera(const bool camera) {
  if (!freeink::metalio::setOutput(freeink::metalio::PIN_USB_MUX, !camera))
    log("P0.0 %s: expander write failed", camera ? "low" : "high");
}

// The camera's supply and switch as they stand (camera.log).
void logPower(const char* when) {
  charger::Status s;
  uint16_t latch = 0;
  uint16_t pins = 0;
  const bool chg = charger::read(s);
  const bool io = freeink::metalio::readRegister(2, latch) && freeink::metalio::readRegister(0, pins);
  log("%s: charger vbus_stat %d ctrl3 0x%02X, P0.0 latch %d pin %d", when, chg ? s.vbusStat : -1, s.ctrl3,
      io ? latch & 1 : -1, io ? pins & 1 : -1);
}

void libTask(void*) {
  while (!libStop.load()) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(pdMS_TO_TICKS(50), &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
  libDone.store(true);
  vTaskDelete(nullptr);
}

// The IDF log (errors only in these libs: the USB host's enumeration failures
// among them) while the session runs.
int captureLog(const char* fmt, va_list args) {
  char line[kLineBytes];
  const int n = vsnprintf(line, sizeof(line), fmt, args);
  if (lines) xQueueSend(lines, line, 0);
  return n;
}

void drainLines() {
  char line[kLineBytes];
  while (lines && xQueueReceive(lines, line, 0) == pdPASS) {
    line[kLineBytes - 1] = 0;
    size_t len = strlen(line);
    while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
    log("| %s", line);
  }
}

void beginCapture() {
  lines = xQueueCreate(kLineSlots, kLineBytes);
  if (lines) consoleLog = esp_log_set_vprintf(captureLog);
}

void endCapture() {
  if (!lines) return;
  esp_log_set_vprintf(consoleLog);
  drainLines();
  vQueueDelete(lines);
  lines = nullptr;
}

// The Arduino libs build the USB host with CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK,
// and then a host without this callback aborts every enumeration at "select
// configuration" (IDF 5.5 enum.c, select_active_configuration) with a warning
// these libs leave out: num_devices says 1, nothing is ever enumerated. Takes
// every device, in its first configuration, and notes what it is. Runs on the
// USB host task.
bool onEnumFilter(const usb_device_desc_t* dd, uint8_t*) {
  char line[kLineBytes];
  snprintf(line, sizeof(line), "enumerating %04x:%04x class %02x/%02x/%02x, ep0 %u bytes, %u configurations",
           dd->idVendor, dd->idProduct, dd->bDeviceClass, dd->bDeviceSubClass, dd->bDeviceProtocol,
           dd->bMaxPacketSize0, dd->bNumConfigurations);
  if (lines) xQueueSend(lines, line, 0);
  return true;
}

// A client of our own, polled by the session: when a device finishes enumeration.
void onClientEvent(const usb_host_client_event_msg_t* msg, void*) {
  if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) log("enumerated: address %u", msg->new_dev.address);
}

void onDriverEvent(const uvc_host_driver_event_data_t* event, void*) {
  if (event->type != UVC_HOST_DRIVER_EVENT_DEVICE_CONNECTED) return;
  devAddr.store(event->device_connected.dev_addr);
  streamIndex.store(event->device_connected.uvc_stream_index);
  modeCount.store(event->device_connected.frame_info_num);
  connected.store(true);
}

void onStreamEvent(const uvc_host_stream_event_data_t* event, void*) {
  if (event->type == UVC_HOST_TRANSFER_ERROR) transferErrors.fetch_add(1);
  if (event->type == UVC_HOST_FRAME_BUFFER_OVERFLOW) overflows.fetch_add(1);
  if (event->type == UVC_HOST_FRAME_BUFFER_UNDERFLOW) underflows.fetch_add(1);
}

// Queued frames stay ours (false) until the loop returns them.
bool onFrame(const uvc_host_frame_t* frame, void*) { return xQueueSend(frames, &frame, 0) != pdPASS; }

void returnQueuedFrames(uvc_host_stream_hdl_t stream) {
  const uvc_host_frame_t* frame = nullptr;
  while (xQueueReceive(frames, &frame, 0) == pdPASS) uvc_host_frame_return(stream, const_cast<uvc_host_frame_t*>(frame));
}

// The smallest MJPEG mode of at least preferredPixels (and 240 rows), else the largest one.
Mode pickMode() {
  size_t count = modeCount.load();
  if (count == 0 || count > 64) count = 64;
  std::vector<uvc_host_frame_info_t> list(count);
  if (uvc_host_get_frame_list(devAddr.load(), streamIndex.load(), reinterpret_cast<uvc_host_frame_info_t(*)[]>(list.data()),
                              &count) != ESP_OK)
    return {};
  Mode best, largest;
  for (size_t i = 0; i < count && i < list.size(); ++i) {
    if (list[i].format != UVC_VS_FORMAT_MJPEG) continue;
    const Mode m{static_cast<uint16_t>(list[i].h_res), static_cast<uint16_t>(list[i].v_res)};
    log("mode %ux%u MJPEG", m.w, m.h);
    if (m.pixels() >= preferredPixels.load() && m.h >= 240 && (!best.w || m.pixels() < best.pixels())) best = m;
    if (m.pixels() > largest.pixels()) largest = m;
  }
  return best.w ? best : largest;
}

// Frame buffers in PSRAM; transfers (URBs) come from internal DMA RAM.
size_t frameBytes(const Mode& m) {
  if (m.pixels() <= 320 * 240) return 64 * 1024;
  if (m.pixels() <= 640 * 480) return 160 * 1024;
  return 320 * 1024;
}
int urbCount(const Mode& m) { return m.pixels() <= 640 * 480 ? 3 : 2; }
size_t urbBytes(const Mode& m) { return m.pixels() <= 640 * 480 ? 4 * 1024 : 8 * 1024; }

// MJPEG frames may leave out the Huffman tables (UVC payload spec); the
// decoders here and in the cloud need them: the standard ones (ITU T.81 K.3).
constexpr uint8_t kStdDht[] = {
    0xFF, 0xC4, 0x01, 0xA2,
    0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D,
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08, 0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
    0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5,
    0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA,
    0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77,
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xA1, 0xB1, 0xC1, 0x09, 0x23, 0x33, 0x52, 0xF0,
    0x15, 0x62, 0x72, 0xD1, 0x0A, 0x16, 0x24, 0x34, 0xE1, 0x25, 0xF1, 0x17, 0x18, 0x19, 0x1A, 0x26,
    0x27, 0x28, 0x29, 0x2A, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6A, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3, 0xA4, 0xA5,
    0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3,
    0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9, 0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA,
    0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF2, 0xF3, 0xF4, 0xF5, 0xF6, 0xF7, 0xF8,
    0xF9, 0xFA,
};
static_assert(sizeof(kStdDht) == 2 + 0x1A2, "DHT segment length");

// True when a DHT segment comes before the scan.
bool hasHuffmanTables(const uint8_t* data, const size_t len) {
  size_t i = 2;
  while (i + 4 <= len && data[i] == 0xFF) {
    const uint8_t marker = data[i + 1];
    if (marker == 0xC4) return true;
    if (marker == 0xDA) return false;
    i += 2 + ((data[i + 2] << 8) | data[i + 3]);
  }
  return false;
}

// Copies the frame (to its last EOI) into `jpeg`, with the standard tables when it has none.
bool keepFrame(const uvc_host_frame_t* frame, std::vector<uint8_t>& jpeg) {
  size_t len = frame->data_len;
  while (len > 4 && !(frame->data[len - 2] == 0xFF && frame->data[len - 1] == 0xD9)) --len;
  if (len <= 4) return false;
  const bool tables = hasHuffmanTables(frame->data, len);
  const size_t total = len + (tables ? 0 : sizeof(kStdDht));
  if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < total + 1024) return false;
  jpeg.reserve(total);
  jpeg.assign(frame->data, frame->data + 2);
  if (!tables) jpeg.insert(jpeg.end(), kStdDht, kStdDht + sizeof(kStdDht));
  jpeg.insert(jpeg.end(), frame->data + 2, frame->data + len);
  log("frame %u bytes%s", static_cast<unsigned>(len), tables ? "" : ", standard Huffman tables added");
  return true;
}

// Opens the stream, skips the warm-up frames and keeps the next whole JPEG.
bool grab(std::vector<uint8_t>& jpeg, Shot& shot, const uint32_t start) {
  const Mode mode = pickMode();
  if (!mode.w) {
    log("no MJPEG mode");
    return false;
  }
  uvc_host_stream_config_t cfg = {};
  cfg.event_cb = onStreamEvent;
  cfg.frame_cb = onFrame;
  cfg.usb.dev_addr = devAddr.load();
  cfg.usb.vid = UVC_HOST_ANY_VID;
  cfg.usb.pid = UVC_HOST_ANY_PID;
  cfg.usb.uvc_stream_index = streamIndex.load();
  cfg.vs_format.h_res = mode.w;
  cfg.vs_format.v_res = mode.h;
  cfg.vs_format.fps = 0;  // the camera's default rate
  cfg.vs_format.format = UVC_VS_FORMAT_MJPEG;
  cfg.advanced.number_of_frame_buffers = kFrameBuffers;
  cfg.advanced.frame_size = frameBytes(mode);
  cfg.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM;
  cfg.advanced.number_of_urbs = urbCount(mode);
  cfg.advanced.urb_size = urbBytes(mode);
  uvc_host_stream_hdl_t stream = nullptr;
  esp_err_t err = uvc_host_stream_open(&cfg, pdMS_TO_TICKS(kOpenMs), &stream);
  if (err != ESP_OK) {
    log("stream_open %ux%u: %s (dma free %u)", mode.w, mode.h, esp_err_to_name(err),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL)));
    return false;
  }
  shot.width = mode.w;
  shot.height = mode.h;
  err = uvc_host_stream_start(stream);
  log("stream %ux%u start: %s", mode.w, mode.h, esp_err_to_name(err));
  bool kept = false;
  int jpegs = 0, others = 0;
  const uint32_t streamAt = bobo::time::millis();
  const size_t flat = mode.pixels() / kFlatBytesDiv;
  size_t largest = 0;          // the largest frame after the warm-up (kept in `jpeg` meanwhile)
  char sizes[120] = {};        // the frames' sizes in KB, for the log
  size_t sizesLen = 0;
  while (err == ESP_OK && !kept && bobo::time::millis() - start < kFrameByMs) {
    const uvc_host_frame_t* frame = nullptr;
    if (xQueueReceive(frames, &frame, pdMS_TO_TICKS(100)) != pdPASS) continue;
    const bool isJpeg = frame->data_len > 4 && frame->data[0] == 0xFF && frame->data[1] == 0xD8;
    const uint32_t since = bobo::time::millis() - streamAt;
    if (!isJpeg) {
      ++others;
    } else {
      ++jpegs;
      if (sizesLen + 8 < sizeof(sizes))
        sizesLen += snprintf(sizes + sizesLen, sizeof(sizes) - sizesLen, "%s%.1f", sizesLen ? " " : "",
                             frame->data_len / 1024.0);
      if (jpegs > kWarmupFrames && since >= kWarmupMs) {
        if (frame->data_len >= flat) {
          kept = keepFrame(frame, jpeg);
        } else if (frame->data_len > largest && keepFrame(frame, jpeg)) {
          largest = frame->data_len;  // a fallback, while frames stay flat
        }
        if (!kept && since >= kSettleMaxMs && largest) kept = true;
      }
    }
    uvc_host_frame_return(stream, const_cast<uvc_host_frame_t*>(frame));
  }
  log("frames: %d jpeg, %d other in %lu ms; errors %u, overflow %u, underflow %u", jpegs, others,
      static_cast<unsigned long>(bobo::time::millis() - streamAt), static_cast<unsigned>(transferErrors.load()),
      static_cast<unsigned>(overflows.load()), static_cast<unsigned>(underflows.load()));
  log("sizes KB: %s (flat below %u B)", sizes, static_cast<unsigned>(flat));
  if (err == ESP_OK) uvc_host_stream_stop(stream);
  returnQueuedFrames(stream);
  err = uvc_host_stream_close(stream);
  if (err != ESP_OK) log("stream_close: %s", esp_err_to_name(err));
  return kept;
}

// What the enumerated device offers (camera.log): usb_host_uvc only takes a
// video function grouped by an interface association descriptor (IAD).
void logDevice(const uint8_t addr) {
  usb_host_client_config_t cfg = {};
  cfg.is_synchronous = false;
  cfg.max_num_event_msg = 2;
  cfg.async.client_event_callback = [](const usb_host_client_event_msg_t*, void*) {};
  usb_host_client_handle_t client = nullptr;
  usb_device_handle_t dev = nullptr;
  if (usb_host_client_register(&cfg, &client) != ESP_OK) return;
  if (usb_host_device_open(client, addr, &dev) == ESP_OK) {
    const usb_device_desc_t* dd = nullptr;
    const usb_config_desc_t* cd = nullptr;
    if (usb_host_get_device_descriptor(dev, &dd) == ESP_OK)
      log("device %04x:%04x class %02x/%02x/%02x", dd->idVendor, dd->idProduct, dd->bDeviceClass, dd->bDeviceSubClass,
          dd->bDeviceProtocol);
    if (usb_host_get_active_config_descriptor(dev, &cd) == ESP_OK) {
      const auto* p = reinterpret_cast<const uint8_t*>(cd);
      uint8_t subclass = 0;
      for (size_t i = 0; i + 2 <= cd->wTotalLength && p[i] >= 2; i += p[i]) {
        const uint8_t len = p[i], type = p[i + 1];
        if (type == 0x0B && len >= 8) {
          log("IAD first %u count %u class %02x/%02x", p[i + 2], p[i + 3], p[i + 4], p[i + 5]);
        } else if (type == 0x04 && len >= 9) {
          subclass = p[i + 5] == 0x0E ? p[i + 6] : 0;
          if (p[i + 3] == 0)
            log("interface %u class %02x/%02x, %u endpoints", p[i + 2], p[i + 5], p[i + 6], p[i + 4]);
        } else if (type == 0x24 && subclass == 2 && len >= 9 && (p[i + 2] == 0x05 || p[i + 2] == 0x07)) {
          log("  %s %ux%u", p[i + 2] == 0x07 ? "MJPEG" : "raw", p[i + 5] | (p[i + 6] << 8), p[i + 7] | (p[i + 8] << 8));
        }
      }
    }
    usb_host_device_close(client, dev);
  }
  usb_host_client_deregister(client);
}

// The enumerated devices (num_devices also counts one whose enumeration never
// finished): their number, the first one's address in `first`. Logged when the
// answer changes.
int enumerated(uint8_t& first, int& lastCount, esp_err_t& lastErr, const uint32_t start) {
  uint8_t addrs[4] = {};
  int n = 0;
  const esp_err_t err = usb_host_device_addr_list_fill(sizeof(addrs), addrs, &n);
  if (err != lastErr || n != lastCount) {
    log("address list: %s, %d at %lu ms", esp_err_to_name(err), n, static_cast<unsigned long>(bobo::time::millis() - start));
    lastErr = err;
    lastCount = n;
  }
  if (err != ESP_OK || n <= 0) return 0;
  first = addrs[0];
  return n;
}

// The device enumerated but the driver raised no DEVICE_CONNECTED: ask it for the
// device's modes directly (stream 0); dump the descriptors when it has none.
bool findByAddress(const uint8_t addr) {
  size_t count = 0;
  const esp_err_t err = uvc_host_get_frame_list(addr, 0, nullptr, &count);
  log("address %u: frame list %s, %u modes", addr, esp_err_to_name(err), static_cast<unsigned>(count));
  if (err == ESP_OK && count > 0) {
    devAddr.store(addr);
    streamIndex.store(0);
    modeCount.store(count);
    return true;
  }
  logDevice(addr);
  return false;
}

// The host has let go of every device (the switched-away camera included).
bool devicesGone(const uint32_t waitMs) {
  const uint32_t start = bobo::time::millis();
  for (;;) {
    usb_host_lib_info_t info = {};
    if (usb_host_lib_info(&info) == ESP_OK && info.num_devices == 0) return true;
    if (bobo::time::millis() - start >= waitMs) return false;
    bobo::time::delay(20);
  }
}

// --- One session: bringUp() .. tearDown(), for run() or a live view ---

uint32_t sessionStart = 0;
bool hostUp = false;
bool uvcUp = false;
usb_host_client_handle_t watcher = nullptr;

// Restarts the chip `us` from now unless disarmed: a USB host step that hangs.
void armDeadline(const uint64_t us) {
  if (!deadline) {
    esp_timer_create_args_t args = {};
    args.callback = onDeadline;
    args.name = "cam_deadline";
    esp_timer_create(&args, &deadline);
  }
  if (!deadline) return;
  esp_timer_stop(deadline);  // ESP_ERR_INVALID_STATE when it was not running
  esp_timer_start_once(deadline, us);
}

void disarmDeadline() {
  if (deadline) esp_timer_stop(deadline);
}

// Power, the switch, the USB host and the UVC driver; then waits for the camera.
// True when one answered (devAddr, streamIndex and modeCount set).
bool bringUp(const uint64_t deadlineUs) {
  const uint32_t start = sessionStart = bobo::time::millis();
  armDeadline(deadlineUs);
  log("internal %u (largest %u), dma %u, psram %u",
      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
      static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL)),
      static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  connected.store(false);
  modeCount.store(0);
  transferErrors.store(0);
  overflows.store(0);
  underflows.store(0);
  hostUp = uvcUp = false;
  watcher = nullptr;
  if (!frames) frames = xQueueCreate(kFrameBuffers, sizeof(const uvc_host_frame_t*));
  beginCapture();

  // Power, then the switch: the camera sees VBUS and D+/D- together.
  if (!charger::setOtg(true)) log("OTG boost did not start");
  selectCamera(true);
  bobo::time::delay(kMuxSettleMs);
  logPower("camera side");

  bool found = false;
  usb_serial_jtag_ll_phy_enable_pad(false);
  usb_host_config_t hostCfg = {};
  hostCfg.root_port_unpowered = true;  // powered once the event task and the driver run
  hostCfg.intr_flags = ESP_INTR_FLAG_LOWMED;
  hostCfg.enum_filter_cb = onEnumFilter;
  esp_err_t err = frames ? usb_host_install(&hostCfg) : ESP_ERR_NO_MEM;
  if (err != ESP_OK) {
    log("usb_host_install: %s", esp_err_to_name(err));
  } else {
    hostUp = true;
    libStop.store(false);
    libDone.store(false);
    if (xTaskCreatePinnedToCore(libTask, "cam_usb", 4096, nullptr, kLibPriority, nullptr, kCore) != pdPASS) {
      libDone.store(true);
      log("usb task: no memory");
    } else {
      uvc_host_driver_config_t uvcCfg = {};
      uvcCfg.driver_task_stack_size = 5 * 1024;
      uvcCfg.driver_task_priority = kLibPriority + 1;
      uvcCfg.xCoreID = kCore;
      uvcCfg.create_background_task = true;
      uvcCfg.event_cb = onDriverEvent;
      err = uvc_host_install(&uvcCfg);
      uvcUp = err == ESP_OK;
      if (!uvcUp) log("uvc_host_install: %s", esp_err_to_name(err));
    }
  }
  if (uvcUp) {
    usb_host_client_config_t clientCfg = {};
    clientCfg.is_synchronous = false;
    clientCfg.max_num_event_msg = 4;
    clientCfg.async.client_event_callback = onClientEvent;
    if ((err = usb_host_client_register(&clientCfg, &watcher)) != ESP_OK) {
      log("watch client: %s", esp_err_to_name(err));
      watcher = nullptr;
    }
  }
  if (uvcUp && (err = usb_host_lib_set_root_port_power(true)) != ESP_OK) {
    log("root port power: %s", esp_err_to_name(err));
  } else if (uvcUp) {
    int devices = 0;
    int listed = -1;
    esp_err_t listErr = ESP_OK;
    uint8_t addr = 0;
    uint32_t listedAt = 0;
    while (!connected.load() && bobo::time::millis() - start < kConnectMs) {
      drainLines();
      if (watcher) usb_host_client_handle_events(watcher, 0);
      usb_host_lib_info_t info = {};
      if (usb_host_lib_info(&info) == ESP_OK && info.num_devices != devices) {
        devices = info.num_devices;
        log("usb devices: %d at %lu ms", devices, static_cast<unsigned long>(bobo::time::millis() - start));
      }
      if (devices > 0 && bobo::time::millis() - listedAt >= kListEveryMs) {
        listedAt = bobo::time::millis();
        enumerated(addr, listed, listErr, start);
      }
      bobo::time::delay(20);
    }
    drainLines();
    found = connected.load() || (devices > 0 && enumerated(addr, listed, listErr, start) > 0 && findByAddress(addr));
    if (!found) logPower("no camera");
    if (found)
      log("camera at %lu ms: address %u, stream %u, %u modes", static_cast<unsigned long>(bobo::time::millis() - start),
          devAddr.load(), streamIndex.load(), static_cast<unsigned>(modeCount.load()));
    else
      log("no camera after %lu ms", static_cast<unsigned long>(bobo::time::millis() - start));
  }
  return found;
}

// Back: the switch to the connector unplugs the camera, the host frees it; the
// boost off, the driver and the host uninstalled, the PHY to the console (a host
// left installed restarts the chip). `shot.ms`: the whole session.
void tearDown(Shot& shot) {
  esp_err_t err = ESP_OK;
  selectCamera(false);
  const bool gone = !hostUp || devicesGone(kGoneMs);
  if (!gone) log("the camera is still listed %u ms after the switch", static_cast<unsigned>(kGoneMs));
  if (!charger::setOtg(false)) log("OTG boost did not stop");
  bool clean = gone;
  // Before the driver's own client: its leaving is the NO_CLIENTS that frees the devices.
  if (watcher && (err = usb_host_client_deregister(watcher)) != ESP_OK) log("watch client: %s", esp_err_to_name(err));
  if (uvcUp && (err = uvc_host_uninstall()) != ESP_OK) {
    log("uvc_host_uninstall: %s", esp_err_to_name(err));
    clean = false;
  }
  if (hostUp && !libDone.load()) {
    bobo::time::delay(50);  // the NO_CLIENTS event
    libStop.store(true);
    usb_host_lib_unblock();
    for (uint32_t waited = 0; !libDone.load() && waited < 500; waited += 10) bobo::time::delay(10);
    clean = clean && libDone.load();
  }
  if (hostUp && clean && (err = usb_host_uninstall()) != ESP_OK) {
    log("usb_host_uninstall: %s", esp_err_to_name(err));
    clean = false;
  }
  endCapture();
  phyToConsole();
  if (hostUp && !clean) {
    log("USB host left installed: restarting");
    bobo::time::delay(50);
    esp_restart();
  }
  disarmDeadline();
  hostUp = uvcUp = false;
  watcher = nullptr;
  shot.ms = bobo::time::millis() - sessionStart;
  log("restored at %lu ms", static_cast<unsigned long>(shot.ms));
}

// --- Live view: the stream runs and every whole frame is copied into a slot ---

constexpr uint64_t kLiveUpUs = 11000ULL * 1000;   // bring-up and the stream's start
constexpr uint64_t kLiveDownUs = 5000ULL * 1000;  // the stream's end and the teardown
constexpr int kLiveFrameBuffers = 3;
bool liveOn = false;
uvc_host_stream_hdl_t liveStream = nullptr;
Mode liveMode;
uint32_t liveAt = 0;  // millis() when the stream started
std::atomic<uint32_t> liveFrames{0};
// The newest whole JPEG (SOI to its last EOI), in PSRAM. The driver's task writes
// it under a try-lock (a frame that meets a reader is dropped: the next follows in
// a few dozen ms); readers copy it out under the lock.
std::mutex slotLock;
uint8_t* slotData = nullptr;
size_t slotCap = 0;
size_t slotLen = 0;
std::atomic<uint32_t> slotSeq{0};

// On the UVC driver's task: the buffer goes back to the driver at once.
bool onLiveFrame(const uvc_host_frame_t* frame, void*) {
  liveFrames.fetch_add(1, std::memory_order_relaxed);
  const uint8_t* d = frame->data;
  size_t len = frame->data_len;
  if (len <= 4 || d[0] != 0xFF || d[1] != 0xD8) return true;
  while (len > 4 && !(d[len - 2] == 0xFF && d[len - 1] == 0xD9)) --len;
  if (len <= 4 || !slotLock.try_lock()) return true;
  if (slotData && len <= slotCap) {
    memcpy(slotData, d, len);
    slotLen = len;
    slotSeq.fetch_add(1, std::memory_order_release);
  }
  slotLock.unlock();
  return true;
}

// The slot's frame into `jpeg`, with the standard Huffman tables when it has none.
// Under slotLock.
bool copySlot(std::vector<uint8_t>& jpeg) {
  if (!slotData || slotLen <= 4) return false;
  const bool tables = hasHuffmanTables(slotData, slotLen);
  const size_t total = slotLen + (tables ? 0 : sizeof(kStdDht));
  if (jpeg.capacity() < total && heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < total + 1024) return false;
  jpeg.clear();
  jpeg.reserve(total);
  jpeg.insert(jpeg.end(), slotData, slotData + 2);
  if (!tables) jpeg.insert(jpeg.end(), kStdDht, kStdDht + sizeof(kStdDht));
  jpeg.insert(jpeg.end(), slotData + 2, slotData + slotLen);
  return true;
}

void freeSlot() {
  std::lock_guard<std::mutex> g(slotLock);  // the driver's task may be copying a frame in
  heap_caps_free(slotData);
  slotData = nullptr;
  slotCap = slotLen = 0;
}

// The stream for the live view: the mode run() would grab, frames into the slot.
bool openLive(Shot& shot) {
  const Mode mode = pickMode();
  if (!mode.w) {
    log("no MJPEG mode");
    return false;
  }
  {
    std::lock_guard<std::mutex> g(slotLock);
    slotData = static_cast<uint8_t*>(heap_caps_malloc(frameBytes(mode), MALLOC_CAP_SPIRAM));
    slotCap = slotData ? frameBytes(mode) : 0;
    slotLen = 0;
    slotSeq.store(0);
  }
  if (!slotData) {
    log("live: no PSRAM for the frame slot");
    return false;
  }
  uvc_host_stream_config_t cfg = {};
  cfg.event_cb = onStreamEvent;
  cfg.frame_cb = onLiveFrame;
  cfg.usb.dev_addr = devAddr.load();
  cfg.usb.vid = UVC_HOST_ANY_VID;
  cfg.usb.pid = UVC_HOST_ANY_PID;
  cfg.usb.uvc_stream_index = streamIndex.load();
  cfg.vs_format.h_res = mode.w;
  cfg.vs_format.v_res = mode.h;
  cfg.vs_format.fps = 0;  // the camera's default rate
  cfg.vs_format.format = UVC_VS_FORMAT_MJPEG;
  cfg.advanced.number_of_frame_buffers = kLiveFrameBuffers;
  cfg.advanced.frame_size = frameBytes(mode);
  cfg.advanced.frame_heap_caps = MALLOC_CAP_SPIRAM;
  cfg.advanced.number_of_urbs = urbCount(mode);
  cfg.advanced.urb_size = urbBytes(mode);
  esp_err_t err = uvc_host_stream_open(&cfg, pdMS_TO_TICKS(kOpenMs), &liveStream);
  if (err != ESP_OK) {
    log("stream_open %ux%u: %s (dma free %u)", mode.w, mode.h, esp_err_to_name(err),
        static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL)));
    liveStream = nullptr;
  } else {
    err = uvc_host_stream_start(liveStream);
    log("live %ux%u start: %s", mode.w, mode.h, esp_err_to_name(err));
    if (err != ESP_OK) {
      uvc_host_stream_close(liveStream);
      liveStream = nullptr;
    }
  }
  if (!liveStream) {
    freeSlot();
    return false;
  }
  liveMode = mode;
  liveAt = bobo::time::millis();
  liveFrames.store(0);
  shot.width = mode.w;
  shot.height = mode.h;
  return true;
}

void closeLive() {
  if (!liveStream) return;
  log("live: %u frames in %lu ms; errors %u, overflow %u, underflow %u", static_cast<unsigned>(liveFrames.load()),
      static_cast<unsigned long>(bobo::time::millis() - liveAt), static_cast<unsigned>(transferErrors.load()),
      static_cast<unsigned>(overflows.load()), static_cast<unsigned>(underflows.load()));
  uvc_host_stream_stop(liveStream);
  const esp_err_t err = uvc_host_stream_close(liveStream);
  if (err != ESP_OK) log("stream_close: %s", esp_err_to_name(err));
  liveStream = nullptr;
  freeSlot();
}

}  // namespace

bool supported() { return BoardConfig::isMetalioEInk4(); }

void setPreferredWidth(const uint16_t width) {
  const uint32_t w = width ? width : 320;
  preferredPixels.store(w * w * 3 / 4);
}

bool run(std::vector<uint8_t>* jpeg, Shot& shot) {
  const bool found = bringUp(kDeadlineUs);
  const bool grabbed = found && jpeg && grab(*jpeg, shot, sessionStart);
  tearDown(shot);
  return jpeg ? grabbed : found;
}

bool liveBegin(Shot& shot) {
  if (liveOn) return true;
  if (!bringUp(kLiveUpUs) || !openLive(shot)) {
    armDeadline(kLiveDownUs);
    tearDown(shot);
    return false;
  }
  disarmDeadline();  // streaming: nothing waits on the host until liveEnd()
  liveOn = true;
  return true;
}

uint32_t liveSeq() { return slotSeq.load(std::memory_order_acquire); }

bool liveFrame(std::vector<uint8_t>& jpeg, uint32_t& seq) {
  std::lock_guard<std::mutex> g(slotLock);
  const uint32_t newest = slotSeq.load();
  if (!slotLen || newest == seq || !copySlot(jpeg)) return false;
  seq = newest;
  return true;
}

bool liveTake(std::vector<uint8_t>& jpeg) {
  if (!liveOn) return false;
  // While auto exposure settles (the stream's first seconds) a flat frame waits
  // for a better one, as grab() does.
  const size_t flat = liveMode.pixels() / kFlatBytesDiv;
  for (;;) {
    const bool settled = bobo::time::millis() - liveAt >= kSettleMaxMs;
    size_t len = 0;
    bool ok = false;
    {
      std::lock_guard<std::mutex> g(slotLock);
      len = slotLen;
      if (len && (len >= flat || settled)) ok = copySlot(jpeg);
    }
    if (ok || (len && settled) || bobo::time::millis() - liveAt >= kSettleMaxMs + 1000) {
      log("shot: %s, frame %u bytes%s at %lu ms", ok ? "kept" : "none", static_cast<unsigned>(len),
          len && len < flat ? " (flat)" : "", static_cast<unsigned long>(bobo::time::millis() - liveAt));
      return ok;
    }
    bobo::time::delay(20);
  }
}

void liveEnd(Shot& shot) {
  if (!liveOn) return;
  liveOn = false;
  armDeadline(kLiveDownUs);
  closeLive();
  tearDown(shot);
}

}  // namespace camera::backend

#endif  // CAMERA_UVC_BACKEND
