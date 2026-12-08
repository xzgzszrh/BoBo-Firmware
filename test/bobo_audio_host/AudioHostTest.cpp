// bobo::audio / bobo::usb host backend test. Run from the repository root:
//   sh test/bobo_audio_host/run.sh
// Checks the semantics the SiFli backend must match:
// pipes with FreeRTOS static stream buffer rules (capacity - 1, partial send, receive wakes at the trigger level,
// timeouts), the duplex link (open/read/write/close, a failed open leaves the handles null), the frame helpers
// (volume curve, mic shift, played reference), and bobo::usb's forwarding to the storage USB-drive calls.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

// bobo::storage's host backend forwards to the test's `Storage` object; the USB-drive state enum is the stub's.
enum class UsbDriveState { Unsupported, WaitingForHost, Connected, Ejected, Disconnected, IoError };
struct FakeCard {
  UsbDriveState state = UsbDriveState::Unsupported;
  bool beginOk = true;
  bool suspended = false;
  int begins = 0, ends = 0, disconnects = 0;
  bool beginUsbDrive() {
    ++begins;
    if (beginOk) state = UsbDriveState::WaitingForHost;
    return beginOk;
  }
  void endUsbDrive() {
    ++ends;
    state = UsbDriveState::Unsupported;
  }
  UsbDriveState usbDriveState() const { return state; }
  bool disconnectUsbDriveHost() {
    ++disconnects;
    return true;
  }
  bool usbDriveHostSuspended() const { return suspended; }
};
FakeCard Storage;

#include <bobo/audio.h>
#include <bobo/usb.h>

namespace {
int failures = 0;
int checks = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    ++checks;                                                          \
    if (!(cond)) {                                                     \
      ++failures;                                                      \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
    }                                                                  \
  } while (0)

namespace audio = bobo::audio;
using Clock = std::chrono::steady_clock;

long msSince(Clock::time_point t0) {
  return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count());
}

void testFormat() {
  constexpr audio::Format f = audio::kPcm(16000);
  CHECK(f.rate == 16000 && f.channels == 1 && f.bits == 16);
  CHECK(audio::kSupported);
}

void testPipes() {
  uint8_t storage[9];
  audio::PipeControl control;
  audio::Pipe p = audio::pipe_create_static(sizeof(storage), 2, storage, &control);
  CHECK(p != nullptr);
  CHECK(audio::pipe_empty(p));
  // 9 bytes of storage hold 8; a send writes what fits.
  const uint8_t src[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
  CHECK(audio::pipe_send(p, src, 10, 0) == 8);
  CHECK(!audio::pipe_empty(p));
  CHECK(audio::pipe_send(p, src, 1, 0) == 0);  // full
  // A full pipe: a waiting send times out after about `wait`, having written nothing.
  auto t0 = Clock::now();
  CHECK(audio::pipe_send(p, src, 1, bobo::os::ms(30)) == 0);
  CHECK(msSince(t0) >= 25);
  uint8_t dst[16] = {};
  CHECK(audio::pipe_receive(p, dst, 5, 0) == 5);
  CHECK(dst[0] == 1 && dst[4] == 5);
  CHECK(audio::pipe_receive(p, dst, 16, 0) == 3);  // takes what is there
  CHECK(dst[0] == 6 && dst[2] == 8);
  CHECK(audio::pipe_empty(p));
  // Wrap-around keeps the byte order.
  CHECK(audio::pipe_send(p, src, 6, 0) == 6);
  CHECK(audio::pipe_receive(p, dst, 6, 0) == 6);
  CHECK(std::memcmp(dst, src, 6) == 0);
  // An empty pipe: a receive without wait returns 0 at once, with wait times out.
  CHECK(audio::pipe_receive(p, dst, 4, 0) == 0);
  t0 = Clock::now();
  CHECK(audio::pipe_receive(p, dst, 4, bobo::os::ms(30)) == 0);
  CHECK(msSince(t0) >= 25);
  // A non-empty pipe below the trigger level: a waiting receive does not block (FreeRTOS: it blocks only
  // while empty).
  CHECK(audio::pipe_send(p, src, 1, 0) == 1);
  t0 = Clock::now();
  CHECK(audio::pipe_receive(p, dst, 4, bobo::os::ms(500)) == 1);
  CHECK(msSince(t0) < 250);
  // A blocked receiver wakes once `trigger` (2) bytes are queued.
  std::atomic<size_t> got{0};
  std::thread rx([&] { got = audio::pipe_receive(p, dst, 8, bobo::os::ms(2000)); });
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(audio::pipe_send(p, src, 1, 0) == 1);  // below the trigger: still asleep
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  CHECK(got.load() == 0);
  t0 = Clock::now();
  CHECK(audio::pipe_send(p, src + 1, 1, 0) == 1);
  rx.join();
  CHECK(got.load() == 2);
  CHECK(msSince(t0) < 1000);
  // The buffers given at creation come back for freeing; delete leaves them to the caller.
  uint8_t* s = nullptr;
  audio::PipeControl* c = nullptr;
  audio::pipe_static_buffers(p, &s, &c);
  CHECK(s == storage && c == &control);
  audio::pipe_delete(p);
  // Too small / missing buffers fail.
  CHECK(audio::pipe_create_static(1, 1, storage, &control) == nullptr);
  CHECK(audio::pipe_create_static(9, 1, nullptr, &control) == nullptr);
}

void testFrames() {
  CHECK(audio::kSlotsPerFrame >= 1);
  // The squared volume curve: full scale passes, 50 % is a quarter, 0 is silence.
  CHECK(audio::playedSample(audio::speakerSample(1000, 100)) == 1000);
  CHECK(audio::playedSample(audio::speakerSample(1000, 50)) == 250);
  CHECK(audio::playedSample(audio::speakerSample(-1000, 50)) == -250);
  CHECK(audio::playedSample(audio::speakerSample(1000, 0)) == 0);
  // The echo canceller's headroom shift.
  CHECK(audio::micSample(static_cast<audio::Slot>(1024), 0) == 1024);
  CHECK(audio::micSample(static_cast<audio::Slot>(1024), 2) == 256);
  audio::Slot frame[audio::kSlotsPerFrame + 1];
  frame[audio::kSlotsPerFrame] = 77;
  audio::setFrame(frame, static_cast<audio::Slot>(5));
  for (size_t i = 0; i < audio::kSlotsPerFrame; ++i) CHECK(frame[i] == 5);
  CHECK(frame[audio::kSlotsPerFrame] == 77);  // one frame only
}

void testLink() {
  audio::In in;
  audio::Out out;
  CHECK(in.handle == nullptr && out.handle == nullptr);  // value-initialised = closed
  audio::close(in, out);                                // closing a closed link is safe
  CHECK(audio::amplifier(true));
  CHECK(audio::open(in, out, 16000, audio::Route::Speaker, audio::Direction::Both));
  CHECK(in.handle != nullptr && out.handle != nullptr);
  CHECK(audio::host::link().rate == 16000 && audio::host::link().route == audio::Route::Speaker);
  // Capture: what the mic hears comes back as link frames; a read with nothing there times out with 0 bytes.
  const int16_t heard[4] = {10, -20, 30, -40};
  audio::host::hearMic(heard, 4);
  audio::Slot slots[8] = {};
  size_t got = 99;
  CHECK(audio::read(in, slots, sizeof(slots), &got, 100));
  CHECK(got == 4 * sizeof(audio::Slot));
  CHECK(audio::micSample(slots[0]) == 10 && audio::micSample(slots[3]) == -40);
  auto t0 = Clock::now();
  CHECK(audio::read(in, slots, sizeof(slots), &got, 30));
  CHECK(got == 0 && msSince(t0) >= 25);
  // Playback: written frames are played.
  audio::Slot play[3];
  for (int i = 0; i < 3; ++i) audio::setFrame(&play[i], audio::speakerSample(static_cast<int16_t>(100 * (i + 1)), 100));
  size_t written = 0;
  CHECK(audio::write(out, play, sizeof(play), &written, 200));
  CHECK(written == sizeof(play));
  const std::vector<int16_t> played = audio::host::played();
  CHECK(played.size() >= 3 && played[played.size() - 1] == 300);
  audio::close(in, out);
  CHECK(in.handle == nullptr && out.handle == nullptr);
  CHECK(!audio::read(in, slots, sizeof(slots), &got, 10));  // closed
  // A failed open leaves both handles null (the caller's close() is then a no-op).
  audio::host::link().failOpen = true;
  CHECK(!audio::open(in, out, 48000, audio::Route::Bluetooth, audio::Direction::Both));
  CHECK(in.handle == nullptr && out.handle == nullptr);
  audio::close(in, out);
  // A play-only session (A1): reads time out with nothing, playback works.
  CHECK(audio::open(in, out, 16000, audio::Route::Speaker, audio::Direction::Play));
  audio::host::hearMic(heard, 4);
  t0 = Clock::now();
  CHECK(audio::read(in, slots, sizeof(slots), &got, 30));
  CHECK(got == 0 && msSince(t0) >= 25);
  CHECK(audio::write(out, play, sizeof(play), &written, 200) && written == sizeof(play));
  audio::close(in, out);
  { std::lock_guard<std::mutex> lock(audio::host::link().m); audio::host::link().mic.clear(); }
  // A2 / A4 constants.
  CHECK(audio::kMediaRate == 0 || audio::kMediaRate <= 48000);
  CHECK(audio::outputDelayFrames(16000) == 960 + 1600);
  // A3: the audio path runs above the UI loop.
  CHECK(bobo::os::kPriorityUi < bobo::os::kPriorityAudioFeed && bobo::os::kPriorityAudioFeed < bobo::os::kPriorityAudioIo);
  CHECK(audio::amplifier(false));
  CHECK(audio::countEdges(audio::kWordClockPin, 10) == 0);
}

void testUsb() {
  namespace usb = bobo::usb;
  using State = usb::DriveState;
  CHECK(usb::driveState() == State::Unsupported);
  CHECK(!usb::hostConnected(usb::Function::MassStorageSd));
  CHECK(usb::start(usb::Function::MassStorageSd));
  CHECK(Storage.begins == 1 && usb::driveState() == State::WaitingForHost);
  Storage.state = UsbDriveState::Connected;
  CHECK(usb::hostConnected(usb::Function::MassStorageSd));
  Storage.suspended = true;
  CHECK(usb::hostSuspended());
  CHECK(usb::disconnectHost() && Storage.disconnects == 1);
  usb::stop(usb::Function::MassStorageSd);
  CHECK(Storage.ends == 1 && usb::driveState() == State::Unsupported);
  usb::stop(usb::Function::CdcConsole);  // not the drive: nothing ends
  CHECK(Storage.ends == 1);
  Storage.beginOk = false;
  CHECK(!usb::start(usb::Function::MassStorageSd));
  CHECK(!usb::start(usb::Function::None));
  CHECK(usb::start(usb::Function::CdcConsole));
  CHECK(!usb::hostConnected(usb::Function::CdcConsole));
  usb::host::consoleHost() = true;
  CHECK(usb::hostConnected(usb::Function::CdcConsole));
  CHECK(!usb::hostConnected(usb::Function::None));
}
}  // namespace

int main() {
  testFormat();
  testPipes();
  testFrames();
  testLink();
  testUsb();
  std::printf("bobo_audio_host: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
