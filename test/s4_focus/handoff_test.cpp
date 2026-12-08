#include "ai/CapsuleRecorder.h"
#include "ai/PlaybackFocus.h"
#include "ai/VoiceAssistant.h"
#include "audio/BluetoothAudio.h"
#include "audio/LocalPlayback.h"

namespace playback = bobo::audio::playback;
namespace rec = voice::capsule;
using namespace bobo::svc;
using P = PlaybackPhase;
using C = PlaybackCommand;
using voice::playbackFocus::tick;
namespace fs = std::filesystem;

namespace bt {
Mode mode() { return Mode::Local; }
bool headsetConnected() { return false; }
}
namespace voice::capsule {
int pendingCount() { return 0; }
void cancelUpload() { assert(host::onMain()); }
void kick() {}
}
namespace voice {
struct MicBackend final : Backend {
  bool open() override { return voiceAudio().begin(VoiceAudio::Purpose::Chat); }
  bool pump() override { delay(1); return true; }
  void close() override {}
  void say(const char*) override {}
  void interrupt() override {}
};
std::unique_ptr<Backend> makeRealtimeBackend(VoiceAssistant&) { return std::make_unique<MicBackend>(); }
std::unique_ptr<Backend> makeXiaozhiBackend(VoiceAssistant&) { return std::make_unique<MicBackend>(); }
}
// Only the painting and the source of input are simulated. Execute the current panel callback.
struct MappedInputManager {
  static inline bool replay = false;
  static bool replaying() { return replay; }
};
struct FrontlightPanelActivity {
  PlaybackSnapshot paintedMedia_{};
  unsigned long mediaCheckedAt_ = 0;
  void mediaAction(bool);
  void paint() { paintedMedia_ = playback::state(); }
} panel;
#include "panel_action.inc"

namespace {
constexpr OwnerId owner = 26;
MediaRef q[2]{};
PlaybackId id = 0;
void phase(P expected, unsigned index = 0) {
  const auto s = playback::state();
  assert(s.phase == expected && s.session == id && s.index == index);
  assert(playback::backgroundPlaying() == (expected == P::Playing));
}
template<class F> void until(F f) {
  const auto limit = std::chrono::steady_clock::now() + 3s;
  while (!f()) { assert(std::chrono::steady_clock::now() < limit); delay(1); }
}
void cancelKey() { rec::cancelPrewarm(); tick(); }
void warm(unsigned index = 0) {
  rec::prewarm();
  tick();
  phase(P::Interrupted, index);
  assert(rec::holdsAudio() && sim::legacy && sim::files == 0);
}
void launchFailures() {
  host::failPrepare = true;
  rec::prewarm();
  phase(P::Interrupted);
  assert(!rec::holdsAudio() && !sim::legacy);
  host::failPrepare = false;
  tick();
  phase(P::Playing);

  // No ActivityManager 'chat check' or cancelPrewarm() to clean up a failed caller.
  for (auto fault : {0, 1, 2, 3}) {
    warm();
    const int ends = host::ends;
    host::failMutex = fault == 0;
    host::lowRam = fault == 1;
    host::failTask = fault >= 2;
    if (fault == 3) assert(rec::start(123) == rec::Blocker::LowMemory);
    else assert(!voice::assistant().start(voice::Route::Cloud));
    host::failMutex = host::lowRam = host::failTask = false;
    assert(!voice::assistant().running() && !rec::holdsAudio() && !sim::legacy && host::ends == ends + 1);
    phase(P::Interrupted);  // decoder dispatch is not nested inside launch/error cleanup
    tick();
    phase(P::Playing);
  }
}
void assistantHandoff() {
  warm();
  auto& chat = voice::assistant();
  host::childExit.arm();
  assert(chat.start(voice::Route::Cloud));
  until([] { return host::micStarts == 1; });
  assert(!rec::holdsAudio());
  rec::cancelPrewarm();  // key release cannot end chat's module
  chat.stop();
  host::childExit.wait();
  assert(chat.running() && sim::legacy && rec::start(1) == rec::Blocker::MicBusy);
  tick();
  phase(P::Interrupted);
  assert(chat.start(voice::Route::Cloud));  // queue a restart on that same worker
  host::childExit.release();
  until([] { return host::micStarts == 2; });
  tick();
  phase(P::Interrupted);
  chat.stop();
  host::chat.join();
  assert(!chat.running() && !sim::legacy);
  // A *different* legacy PCM user may have acquired the port before main got a tick.
  sim::legacy = true;
  tick();
  phase(P::Interrupted);
  sim::legacy = false;
  tick();
  phase(P::Playing);
}
void panelIntent() {
  panel.paint(); panel.mediaAction(false);  // user paused before pressing the voice key
  const int pausedStarts = host::mediaStarts;
  rec::prewarm();
  assert(sim::legacy && rec::holdsAudio());
  cancelKey();
  phase(P::Paused);
  assert(host::mediaStarts == pausedStarts);
  panel.paint(); panel.mediaAction(false);
  phase(P::Playing);

  warm();
  sim::broken = true;  // restart cannot establish healthy TX
  cancelKey();
  phase(P::Paused);
  const int failedStarts = host::mediaStarts;
  sim::broken = false;
  tick(); tick();
  assert(host::mediaStarts == failedStarts && !sim::files);
  panel.paint(); panel.mediaAction(false);
  phase(P::Playing);

  panel.paint();  // displayed Playing predates preemption
  warm();
  panel.mediaAction(true);
  phase(P::Interrupted);
  panel.paint();
  MappedInputManager::replay = true;
  panel.mediaAction(true);
  MappedInputManager::replay = false;
  phase(P::Interrupted);
  panel.mediaAction(false);  // actual interrupted row toggles to an explicit Pause
  const int starts = host::mediaStarts;
  cancelKey();
  phase(P::Paused);
  assert(host::mediaStarts == starts);
  panel.paint(); panel.mediaAction(false);
  phase(P::Playing);
  warm();
  const auto beforeSelect = playback::state();
  panel.paint(); panel.mediaAction(true);
  // The executor rechecks the expected identity, even if UI already checked it.
  assert(playback::systemControl(beforeSelect, C::Pause) == Result::NotFound);
  cancelKey();
  phase(P::Paused, 1);
  assert(host::mediaStarts == starts + 1 && playback::snapshot().positionMs == 0);
  panel.paint(); panel.mediaAction(false);
  phase(P::Playing, 1);
}
void earlyStop(bool prewarm) {
  if (prewarm) warm(1);
  const int ends = host::ends;
  host::recEntry.arm();
  assert(rec::start(123) == rec::Blocker::None);
  host::recEntry.wait();
  rec::stop();
  if (!prewarm) sim::legacy = true;  // not the recorder's prewarm to undo
  host::recEntry.release();
  host::capsule.join();
  assert(rec::status() == rec::Status::TooShort && !rec::busy());
  assert(host::ends == ends + int(prewarm) && sim::legacy == !prewarm);
  sim::legacy = false;
  tick();
  phase(P::Playing, 1);
}
void recordAndSleep() {
  until([] { return playback::snapshot().positionMs > 120; });
  warm(1);
  const auto parked = playback::snapshot().positionMs;
  const int starts = host::mediaStarts, ends = host::ends;
  host::childExit.arm();
  host::fileRemove.arm();
  assert(rec::start(123) == rec::Blocker::None);
  until([] { return rec::status() == rec::Status::Recording; });
  assert(!voice::assistant().start(voice::Route::Cloud));
  // enterDeepSleep saves while the filesystem is mounted, *before* capsule stop/waitIdle.
  assert(playback::saveForSleep() == Result::Ok);
  phase(P::Paused, 1);
  rec::stop();
  host::childExit.wait();
  assert(rec::busy() && sim::legacy && rec::status() == rec::Status::Saving);
  tick();
  phase(P::Paused, 1);
  assert(sim::legacy && host::mediaStarts == starts && playback::snapshot().positionMs == parked);
  uint32_t ms = 0;
  assert(playback::sleepPosition(owner, q[1], ms) == Result::Ok && ms == parked);
  assert(playback::sleepPosition(owner, q[0], ms) == Result::NotFound && ms == 0);
  host::childExit.release();
  host::fileRemove.wait();  // capture ended; worker still has SD work
  assert(!sim::legacy && rec::busy());
  sim::legacy = true;  // catch a late second end() after the .part is removed
  host::fileRemove.release();
  host::capsule.join();
  assert(sim::legacy && !rec::busy() && host::ends == ends + 1);
  sim::legacy = false;
  tick(); tick();
  phase(P::Paused, 1);
  assert(sim::files == 0 && host::mediaStarts == starts && playback::snapshot().positionMs == parked);

  panel.paint(); panel.mediaAction(false);
  until([&]{ return playback::snapshot().positionMs > parked + 60; });
  assert(playback::saveForSleep() == Result::Ok);  // directly from Playing
  const auto paused = playback::snapshot().positionMs;
  assert(paused > parked && playback::sleepPosition(owner, q[1], ms) == Result::Ok && ms == paused);
  assert(playback::saveForSleep() == Result::Ok && playback::snapshot().positionMs == paused);
  assert(playback::sleepPosition(owner, q[1], ms) == Result::Ok && ms == paused && !sim::files);

  panel.paint(); panel.mediaAction(false);
  until([&]{ return playback::snapshot().positionMs > paused + 60; });
  warm(1);
  const auto interrupted = playback::snapshot().positionMs;
  Storage.failReplace = true;
  assert(playback::saveForSleep() == Result::Io);
  Storage.failReplace = false;
  cancelKey();
  phase(P::Paused, 1);  // persistence failed, not the pause: no auto-restart
  assert(playback::snapshot().positionMs == interrupted && !sim::files);
  assert(playback::sleepPosition(owner, q[1], ms) == Result::Ok && ms == paused);  // old durable position
}
}  // namespace
int main(int argc, char** argv) {
  assert(argc == 3 && host::onMain());
  sim::root = argv[1];
  fs::create_directories(sim::root + "/Music");
  for (int i = 0; i < 2; ++i) {
    const char* path = i ? "/Music/b.mp3" : "/Music/a.mp3";
    fs::copy_file(argv[2], sim::root + path);
    assert(playback::grantLocal(owner, path, q[i]) == Result::Ok);
  }
  assert(playback::play(owner, q, 2, id) == Result::Ok);
  playback::ownerExited(owner);
  // renderTaskLoop may snapshot as onEnter starts the assistant for the first
  // time (ActivityManager unlocks before onEnter). Never render on the caller.
  std::atomic<bool> done{false}, rendering{false};
  std::thread renderer([&]{
    voice::Snapshot s;
    do {
      voice::assistant().snapshot(s);
      rendering = true;
      std::this_thread::yield();
    } while (!done);
  });
  until([&]{ return rendering.load(); });
  launchFailures();
  assistantHandoff();
  done = true;
  renderer.join();
  panelIntent();
  earlyStop(true); earlyStop(false);
  recordAndSleep();
  playback::revokeOwner(owner);
  assert(!playback::state().session && !sim::files);
  { std::lock_guard lock(sim::queue->m); sim::shutdown = true; sim::queue->cv.notify_one(); }
  sim::worker.join();
  puts("PASS focus integration: failed launches, chat restart, recorder/child teardown, stale/replayed panel, "
       "pause/select intent, interrupted/playing/paused sleep checkpoints");
}
