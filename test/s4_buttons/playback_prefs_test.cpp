#include <GfxRenderer.h>
#include <HalStorage.h>
#include <bobo/storage.h>  // the production code below calls the card through bobo-hal
#include <bobo/usb.h>      // ... and starts the USB drive through bobo::usb

#include <cassert>
#include <cstdio>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "audio/LocalPlayback.h"
#include "util/PlaybackButtonPrefs.h"

namespace pb = bobo::audio::playback;
using pb::PlaybackPhase;
using pb::Result;

static bool mounted = true, failSave = false;
static int volume = 50, persisted = 50, writes = 0, mounts = 0, checks = 0;
bool TestCard::ready() const {
  ++checks;
  return mounted;
}
bool TestCard::beginUsbDrive() {
  assert(mounted && persisted == volume);  // observe the actual order at detach
  mounted = false;
  ++mounts;
  return true;
}
bool VolumeSettings::saveToFile() const {
  assert(mounted);
  ++writes;
  if (failSave) return false;
  persisted = volume;
  return true;
}

static int dispatches = 0;
namespace bobo::audio::playback {
void publish(Snapshot&, const Snapshot&, bool);
bool backgroundVolumeKey(PlaybackId expected, int delta) {
  ++dispatches;
  if (!expected || expected != backgroundSession()) return false;
  volume += delta;
  return true;
}
Result saveForSleep() { return Result::Ok; }
}  // namespace bobo::audio::playback
static void playback(bool detached, PlaybackPhase phase = PlaybackPhase::Playing, unsigned ticket = 71) {
  pb::Snapshot view;
  view.state.session = ticket;
  view.state.phase = phase;
  static pb::Snapshot backing;
  pb::publish(backing, view, detached);
}

static HalGPIO gpio;
static GfxRenderer renderer;
static MappedInputManager mappedInputManager(gpio, renderer);
static bool wakePowerReleasePending, replaceAfterScan;
static void idleDisplayWhileAwake() {
  if (replaceAfterScan) playback(true, PlaybackPhase::Playing, 72);
}
static struct {
  bool reserved = false, exclusive = false;
  bool reservesPlaybackButtons() const { return reserved || exclusive; }
  bool requiresExclusiveStorageLoop() const { return exclusive; }
  void loop() {}
  bool preventAutoSleep() const { return true; }
} activityManager;
namespace support {
void stopUsb() {}
}
static struct { void setPowerSaving(bool) {} } powerManager;
static void delay(unsigned) {}
namespace bobo::time { inline void delay(uint32_t ms) { ::delay(ms); } }  // bobo::time: this stub
static void buttonLoop() {
#include "button_loop.inc"
}

struct Drive {
  enum class State { WaitingForHost, IoError } state = State::WaitingForHost;
  bool preparing = false, startFailed = false, usbActive = false;
  uint32_t startFailureStartedAt = 0, hostWaitStartedAt = 0;
  void requestUpdate() {}
  void enter() {
#define LOG_ERR(...) ((void)0)
#include "handoff.inc"
#undef LOG_ERR
  }
};

static void frame(unsigned elapsed = 20, int key = -1) {
  fakeNow += elapsed;
  for (int i = 0; i < 7; ++i) {
    gpio.pressed[i] = !gpio.keys[i] && i == key;
    gpio.released[i] = gpio.keys[i] && i != key;
    gpio.keys[i] = i == key;
  }
  const auto scans = gpio.scans;
  buttonLoop();
  assert(gpio.scans == scans + 1);
}
static void tap(int key, bool page) {
  const auto alias = key == HalGPIO::BTN_UP ? MappedInputManager::Button::PageBack : MappedInputManager::Button::PageForward;
  frame(20, key);
  assert(mappedInputManager.wasPressed(alias) == page);
  frame();
  assert(mappedInputManager.wasReleased(alias) == page);
}

int main() {
  constexpr int up = HalGPIO::BTN_UP, down = HalGPIO::BTN_DOWN;
  playback(true);
  frame();
  tap(up, true);  // default is page turn even when detached and playing
  SETTINGS.backgroundPlaybackKeys = CrossPointSettings::PLAYBACK_KEYS_VOLUME;
  playback(false);
  tap(up, true);  // foreground playing
  playback(true, PlaybackPhase::Paused);
  tap(up, true);
  playback(true);
  wakePowerReleasePending = true;
  tap(up, true);
  wakePowerReleasePending = false;
  activityManager.reserved = true;
  tap(up, true);
  activityManager.reserved = false;
  frame();
  assert(!dispatches && playbackButtonPrefs::flush() && !writes);

  // A switch between scan and dispatch must not retarget the event or schedule a save.
  frame(20, up);
  replaceAfterScan = true;
  frame();
  replaceAfterScan = false;
  assert(dispatches == 1 && volume == 50 && playbackButtonPrefs::flush() && !writes);

  fakeNow = UINT32_MAX - 250;
  tap(up, false);
  frame(500);  // across clock wrap
  tap(up, false);
  frame(500);
  tap(down, false);
  frame(749);
  assert(!writes && dispatches == 4 && volume == 55);
  frame(1);
  assert(writes == 1 && persisted == 55 && playbackButtonPrefs::flush() && writes == 1);

  tap(up, false);
  failSave = true;
  frame(750);
  assert(writes == 2 && persisted == 55);
  for (int i = 0; i < 100; ++i) frame();
  assert(writes == 2);  // no tight-loop retries
  failSave = false;
  frame(8000);
  assert(writes == 3 && persisted == 60);

  tap(down, false);
  failSave = true;
  Drive failed;
  failed.enter();
  assert(failed.startFailed && !mounts && writes == 4);
  // Even the failure screen has an exclusive loop: don't pump a due retry.
  activityManager.exclusive = true;
  frame(30000);
  assert(writes == 4);
  activityManager.exclusive = false;
  failSave = false;
  Drive drive;
  drive.enter();
  assert(drive.usbActive && mounts == 1 && writes == 5 && persisted == 55);
  activityManager.exclusive = true;
  const int before = checks;
  tap(up, true);
  frame(30000);
  assert(checks == before && writes == 5 && volume == 55);
  std::puts("PASS main playback buttons: routing, stale ticket, coalescing, retry and USB handoff");
}
