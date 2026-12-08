#include "Camera.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <HalStorage.h>
#include <Logging.h>
#include <Preferences.h>
#include <SdPaths.h>
#include <bobo/usb.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "CameraBackend.h"
#include <bobo/time.h>
namespace camera {
namespace {

constexpr const char* kNvs = "camera";
constexpr const char* kNvsPresent = "present";
constexpr const char* kLogPath = sdpaths::kCameraLog;
constexpr const char* kTestPath = kTestJpeg;
constexpr size_t kLogCap = 16 * 1024;           // the log starts over past this
constexpr size_t kMaxJpeg = 2 * 1024 * 1024;   // the cloud's limit for a photo
constexpr uint32_t kConsoleWaitMs = 8000;

enum class Flag : int8_t { Unread, Absent, Present, Unknown };
Flag flag = Flag::Unread;
bool fake = false;
bool running = false;
// The live view, from liveStart() to liveStop(). With CAM:FAKE camera-test.jpg
// stands in, a "new" frame every kFakeFrameMs.
std::atomic<bool> liveOn{false};
std::vector<uint8_t> fakeFrame;
std::atomic<uint32_t> fakeSeq{0};
uint32_t fakeAt = 0;
constexpr uint32_t kFakeFrameMs = 1000;
HalFile logFile;
uint32_t logStart = 0;

Flag storedFlag() {
  if (flag == Flag::Unread) {
    flag = Flag::Unknown;
    Preferences prefs;
    if (prefs.begin(kNvs, true)) {
      if (prefs.isKey(kNvsPresent)) flag = prefs.getUChar(kNvsPresent, 0) ? Flag::Present : Flag::Absent;
      prefs.end();
    }
  }
  return flag;
}

void store(const bool found) {
  flag = found ? Flag::Present : Flag::Absent;
  Preferences prefs;
  if (prefs.begin(kNvs, false)) {
    prefs.putUChar(kNvsPresent, found ? 1 : 0);
    prefs.end();
  }
}

// Opens camera.log for a session (refused while another runs, the board has no
// camera path, or the USB drive owns the port).
bool beginSession(const char* what) {
  if (running || !backend::supported()) return false;
  if (Storage.usbDriveState() != UsbDriveState::Unsupported) {
    LOG_ERR("CAM", "%s refused: the USB drive is running", what);
    return false;
  }
  running = true;
  {
    HalFile old;
    if (Storage.openFileForRead("CAM", kLogPath, old) && old.size() > kLogCap) {
      old.close();
      Storage.remove(kLogPath);
    }
  }
  logFile = Storage.open(kLogPath, O_WRITE | O_CREAT | O_APPEND);
  logStart = bobo::time::millis();
  log("== %s", what);
  return true;
}

void endSession(const bool ok) {
  log("== %s", ok ? "ok" : "failed");
  logFile.close();
  running = false;
}

// Width and height from the JPEG's frame header.
bool jpegSize(const std::vector<uint8_t>& jpeg, uint16_t& w, uint16_t& h) {
  size_t i = 2;
  while (i + 9 < jpeg.size()) {
    if (jpeg[i] != 0xFF) return false;
    const uint8_t marker = jpeg[i + 1];
    const size_t len = (jpeg[i + 2] << 8) | jpeg[i + 3];
    if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
      h = static_cast<uint16_t>((jpeg[i + 5] << 8) | jpeg[i + 6]);
      w = static_cast<uint16_t>((jpeg[i + 7] << 8) | jpeg[i + 8]);
      return w && h;
    }
    i += 2 + len;
  }
  return false;
}

bool readTestJpeg(std::vector<uint8_t>& jpeg, Shot& shot) {
  HalFile file;
  if (!Storage.openFileForRead("CAM", kTestPath, file)) return false;
  const size_t size = file.size();
  if (size < 4 || size > kMaxJpeg || heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < size + 1024) return false;
  jpeg.resize(size);
  if (file.read(jpeg.data(), size) != static_cast<int>(size) || jpeg[0] != 0xFF || jpeg[1] != 0xD8) {
    jpeg.clear();
    return false;
  }
  jpegSize(jpeg, shot.width, shot.height);
  return true;
}

bool writeTestJpeg(const std::vector<uint8_t>& jpeg) {
  HalFile file;
  if (!Storage.openFileForWrite("CAM", kTestPath, file)) return false;
  const bool ok = file.write(jpeg.data(), jpeg.size()) == jpeg.size();
  file.close();
  return ok;
}

// After a session the PC enumerates USB-Serial-JTAG again; give its serial
// driver time to reopen the port before printing a result.
void waitForConsole() {
  const uint32_t start = bobo::time::millis();
  while (!bobo::usb::hostConnected(bobo::usb::Function::CdcConsole) && bobo::time::millis() - start < kConsoleWaitMs) bobo::time::delay(50);
  bobo::time::delay(2500);
}

}  // namespace

void log(const char* fmt, ...) {
  char line[192];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  LOG_INF("CAM", "%s", line);
  if (!logFile) return;
  char stamp[16];
  const int n = snprintf(stamp, sizeof(stamp), "%6lu ", static_cast<unsigned long>(bobo::time::millis() - logStart));
  logFile.write(reinterpret_cast<const uint8_t*>(stamp), static_cast<size_t>(n));
  logFile.write(reinterpret_cast<const uint8_t*>(line), strlen(line));
  logFile.write(static_cast<uint8_t>('\n'));
  logFile.flush();
}

bool present() { return fake || (backend::supported() && storedFlag() == Flag::Present); }

bool probe() {
  Shot shot;
  if (!beginSession("probe")) return present();
  const bool found = backend::run(nullptr, shot);
  store(found);
  endSession(found);
  return found;
}

void probeIfUnknown() {
  if (fake || !backend::supported() || storedFlag() != Flag::Unknown) return;
  if (bobo::usb::hostConnected(bobo::usb::Function::CdcConsole)) return;  // a PC holds the console: never take the port from it
  probe();
}

bool capture(std::vector<uint8_t>& jpeg, Shot* shot) {
  jpeg.clear();
  Shot taken;
  bool ok;
  if (fake) {
    ok = readTestJpeg(jpeg, taken);
  } else {
    if (!beginSession("capture")) return false;
    ok = backend::run(&jpeg, taken) && !jpeg.empty();
    if (ok && storedFlag() != Flag::Present) store(true);
    endSession(ok);
  }
  if (!ok) jpeg.clear();
  if (shot) *shot = taken;
  return ok;
}

bool busy() { return running; }

void setFake(const bool on) { fake = on; }

bool liveStart(Shot* shot) {
  if (liveOn) return true;
  Shot taken;
  if (fake) {
    if (!readTestJpeg(fakeFrame, taken)) return false;
    fakeAt = bobo::time::millis();
    fakeSeq = 1;
  } else {
    if (!beginSession("live")) return false;
    if (!backend::liveBegin(taken)) {
      endSession(false);
      return false;
    }
  }
  liveOn = true;
  if (shot) *shot = taken;
  return true;
}

bool live() { return liveOn; }

uint32_t liveSeq() {
  if (!liveOn) return 0;
  if (!fake) return backend::liveSeq();
  if (bobo::time::millis() - fakeAt >= kFakeFrameMs) {
    fakeAt = bobo::time::millis();
    fakeSeq.fetch_add(1);
  }
  return fakeSeq.load();
}

bool liveFrame(std::vector<uint8_t>& jpeg, uint32_t& seq) {
  if (!liveOn) return false;
  if (!fake) return backend::liveFrame(jpeg, seq);
  const uint32_t newest = fakeSeq.load();
  if (newest == seq || fakeFrame.empty()) return false;
  jpeg = fakeFrame;
  seq = newest;
  return true;
}

bool liveShot(std::vector<uint8_t>& jpeg, Shot* shot) {
  jpeg.clear();
  if (!liveOn) return false;
  bool ok;
  if (fake) {
    jpeg = fakeFrame;
    ok = !jpeg.empty();
  } else {
    ok = backend::liveTake(jpeg);
  }
  if (!ok) jpeg.clear();
  if (ok && shot) jpegSize(jpeg, shot->width, shot->height);
  return ok;
}

void liveStop() {
  if (!liveOn) return;
  liveOn = false;
  if (fake) return;  // fakeFrame stays: a render may still be copying it
  Shot shot;
  backend::liveEnd(shot);
  // NVS after the stream: a flash write stalls the USB interrupt meanwhile.
  if (storedFlag() != Flag::Present) store(true);
  endSession(true);
}

void serialCommand(const char* arg) {
  if (!strcmp(arg, "PROBE")) {
    const bool found = probe();
    waitForConsole();
    logSerial.printf("CAM:PROBE %s\n", found ? "present" : "absent");
  } else if (!strcmp(arg, "SHOT")) {
    // Always the hardware (CAM:FAKE reads the file this writes).
    std::vector<uint8_t> jpeg;
    Shot shot;
    bool ok = beginSession("shot");
    if (ok) {
      ok = backend::run(&jpeg, shot) && !jpeg.empty();
      endSession(ok);
    }
    const bool saved = ok && writeTestJpeg(jpeg);
    waitForConsole();
    if (ok)
      logSerial.printf("CAM:SHOT %ux%u %u bytes in %lu ms, %s %s\n", shot.width, shot.height,
                       static_cast<unsigned>(jpeg.size()), static_cast<unsigned long>(shot.ms),
                       saved ? "saved" : "NOT saved", kTestPath);
    else
      logSerial.println("CAM:SHOT failed (CAM:LOG)");
  } else if (!strcmp(arg, "LOG")) {
    if (!Storage.readFileToStream(kLogPath, logSerial)) logSerial.println("CAM:LOG empty");
    logSerial.println("CAM:LOG end");
  } else if (!strncmp(arg, "MODE:", 5)) {
    backend::setPreferredWidth(static_cast<uint16_t>(atoi(arg + 5)));
    logSerial.printf("CAM:MODE %d\n", atoi(arg + 5));
  } else if (!strncmp(arg, "LIVE:", 5)) {
    // The live view without the page: stream, copy frames as the page would (every
    // 100 ms), take a shot, stop.
    const uint32_t ms = static_cast<uint32_t>(std::clamp(atoi(arg + 5), 1000, 30000));
    Shot shot;
    std::vector<uint8_t> frame;
    std::vector<uint8_t> jpeg;
    uint32_t copied = 0;
    uint32_t seq = 0;
    const bool started = liveStart(&shot);
    const uint32_t begin = bobo::time::millis();
    while (started && bobo::time::millis() - begin < ms) {
      if (liveFrame(frame, seq)) ++copied;
      bobo::time::delay(100);
    }
    const bool shot1 = started && liveShot(jpeg, &shot);
    liveStop();
    const bool saved = shot1 && writeTestJpeg(jpeg);
    if (!fake) waitForConsole();
    logSerial.printf("CAM:LIVE %s: %u frames copied (newest #%u) in %u ms; shot %s %u bytes %ux%u, %s\n",
                     started ? "streamed" : "FAILED", static_cast<unsigned>(copied), static_cast<unsigned>(seq),
                     static_cast<unsigned>(ms), shot1 ? "ok" : "FAILED", static_cast<unsigned>(jpeg.size()),
                     shot.width, shot.height, saved ? "saved" : "not saved");
  } else if (!strcmp(arg, "FAKE:on") || !strcmp(arg, "FAKE:off")) {
    setFake(arg[5] == 'o' && arg[6] == 'n');
    logSerial.printf("CAM:FAKE %s (%s)\n", fake ? "on" : "off", kTestPath);
  } else {
    logSerial.printf("CAM: PROBE | SHOT | LOG | MODE:<width> | FAKE:on|off | LIVE:<ms>  (supported=%d present=%d)\n",
                     backend::supported(),
                     present());
  }
}

#if !CAMERA_UVC_BACKEND
// No camera path on this board.
namespace backend {
bool supported() { return false; }
bool run(std::vector<uint8_t>*, Shot&) { return false; }
void setPreferredWidth(uint16_t) {}
bool liveBegin(Shot&) { return false; }
uint32_t liveSeq() { return 0; }
bool liveFrame(std::vector<uint8_t>&, uint32_t&) { return false; }
bool liveTake(std::vector<uint8_t>&) { return false; }
void liveEnd(Shot&) {}
}  // namespace backend
#endif

}  // namespace camera
