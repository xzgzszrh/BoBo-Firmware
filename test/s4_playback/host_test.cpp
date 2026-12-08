#include <fstream>
#include <vector>

#include "audio/BluetoothAudio.h"
#include "audio/LocalPlayback.h"
using namespace bobo::audio::playback;
using P = PlaybackPhase;
using C = PlaybackCommand;
using R = Result;
namespace bt {
Mode mode() { return sim::headset ? Mode::Headset : Mode::Local; }
bool headsetConnected() { return sim::headset; }
}  // namespace bt
template <class F>
void eventually(F f) {
  for (unsigned i = 0; i < 500 && !f(); ++i) std::this_thread::sleep_for(5ms);
  assert(f());
}
int main(int argc, char** argv) {
  assert(argc == 3);
  sim::root = argv[1];
  std::filesystem::create_directories(sim::root + "/Music/dir.mp3");
  auto copy = [&](const char* n) {
    std::filesystem::copy_file(argv[2], sim::root + "/Music/" + n, std::filesystem::copy_options::overwrite_existing);
  };
  copy("tone.mp3");
  copy("other.mp3");
  const std::string tiny = sim::root + "/Music/short.wav";
  const uint8_t wave[] = {'R', 'I', 'F', 'F', 40,  0,   0,   0,   'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                          16,  0,   0,   0,   1,   0,   1,   0,   128, 62,  0,   0,   0,   125, 0,   0,
                          2,   0,   16,  0,   'd', 'a', 't', 'a', 4,   0,   0,   0,   255, 127, 0,   128};
  std::ofstream(tiny, std::ios::binary).write(reinterpret_cast<const char*>(wave), sizeof(wave));
  MediaRef a = 0, b = 0, shortSong = 0;
  PlaybackId id = 0;
  // All passive entry points before first play: no heap attempt, task, mailbox or card I/O.
  for (int i = 0; i < 20; ++i) {
    Snapshot empty;
    assert(query(1, 42, empty) == R::Denied && !empty.state.session);
    assert(control(1, 42, C::Stop) == R::Denied && systemControl(42, C::Pause) == R::NotFound);
    assert(snapshot().title[0] == 0 && !state().session && !backgroundSession() && !backgroundVolumeKey(5));
    ownerExited(1);
    revokeOwner(1);
    assert(saveForSleep() == R::Ok && setVoiceUse(true, false) == R::Ok);
  }
  assert(!sim::heapCalls && !sim::taskStarts && !sim::queue && !sim::liveAcks && !sim::opens);
  assert(grantLocal(1, "/Music/../x.mp3", a) != R::Ok && !a && !sim::opens);
  assert(grantLocal(1, "/Music/dir.mp3", a) != R::Ok && !a);
  const auto shownBytes = std::filesystem::file_size(sim::root + "/Music/tone.mp3");
  auto opened = sim::opens.load();
  assert(grantLocal(1, "/Music/tone.mp3", shownBytes + 1, 42, a) == R::NotFound && !a);
  assert(grantLocal(1, "/Music/tone.mp3", shownBytes, 0, a) == R::NotFound && !a);
  assert(sim::opens == opened + 2 && !sim::files);  // one checked handle per attempt
  assert(grantLocal(1, "/Music/tone.mp3", shownBytes, 42, a) == R::Ok &&
         grantLocal(2, "/Music/other.mp3", b) == R::Ok && b != a);
  assert(grantLocal(1, "/Music/short.wav", shortSong) == R::Ok && !sim::files);
  assert(!sim::laneAttempts && !sim::queue && !sim::worker.joinable());  // grants alone don't start a lane
  for (auto fault : {sim::Fail::Lane, sim::Fail::Ack, sim::Fail::Inbox, sim::Fail::Task}) {
    sim::fail = fault;
    id = 99;
    assert(play(1, &a, 1, id) == R::NoSpace && !id);
    assert(!sim::queue && !sim::liveAcks && !sim::taskStarts && !snapshot().state.session && !sim::files);
    const auto before = sim::heapCalls.load();
    assert(setVoiceUse(false, true) == R::Ok && saveForSleep() == R::Ok && before == sim::heapCalls);
  }
  // Race first-use callers, including readers that never take the dispatch gate. The initial
  // focus survives every failed creation; only one lane materializes, neither request plays.
  sim::fail = sim::Fail::None;
  const auto attempts = sim::laneAttempts.load();
  std::atomic<bool> go{false};
  auto contender = [&] {
    while (!go.load()) std::this_thread::yield();
    PlaybackId ticket = 99;
    assert(play(1, &a, 1, ticket) == R::Busy && !ticket);
  };
  std::thread first(contender), second(contender);
  go = true;
  for (int i = 0; i < 100; ++i) assert(!snapshot().state.session && !backgroundSession());
  first.join();
  second.join();
  assert(sim::taskStarts == 1 && sim::laneAttempts == attempts + 1 && sim::liveAcks == 1);
  assert(setVoiceUse(false, false) == R::Ok);
  MediaRef mixed[] = {a, b};
  assert(play(1, mixed, 2, id) == R::Denied && !sim::files);
  sim::legacy = true;
  assert(play(1, &a, 1, id) == R::Busy && !id && sim::legacy && !sim::files);
  sim::legacy = false;
  {
    std::vector<MediaRef> refs(1024, a);
    refs[512] = shortSong;
    assert(play(1, refs.data(), refs.size(), id, 512) == R::Ok && id);
  }  // all caller queue storage is gone
  auto stale = state();
  assert(stale.index == 512 && stale.count == 1024);
  ownerExited(1);
  const auto keySession = backgroundSession();
  assert(backgroundPlaying() && keySession == id);
  Snapshot s{};
  assert(query(1, id, s) == R::Denied && !s.state.session);
  eventually([] { return state().index == 513 && snapshot().positionMs > 200; });
  assert(sim::files == 1 && sim::peak > 1000 && !strcmp(snapshot().title, "tone.mp3"));
  assert(systemControl(stale, C::Select, 513) == R::NotFound && state().index == 513);
  assert(backgroundVolumeKey(5) && voice::outputVolume() == 55);
  assert(setVoiceUse(false, true) == R::Ok && state().phase == P::Interrupted && !sim::files && !backgroundPlaying());
  const auto bookmark = snapshot().positionMs;
  assert(bookmark > 100 && bookmark < 1500);
  sim::headset = true;
  assert(setVoiceUse(false, false) == R::Ok && state().route == PlaybackRoute::Headset &&
         snapshot().positionMs >= bookmark);
  sim::headset = false;
  eventually([] { return state().phase == P::Paused; });
  assert(!sim::files && !backgroundVolumeKey(5));
  assert(systemControl(id, C::Resume) == R::Ok && state().route == PlaybackRoute::Speaker);
  assert(saveForSleep() == R::Ok && state().phase == P::Paused && !sim::files);
  auto saved = snapshot().positionMs;
  assert(saved >= bookmark);
  assert(systemControl(id, C::Stop) == R::Ok && !state().session);
  assert(play(1, &a, 1, id) == R::NotFound);  // detached grant table collected on stop
  uint32_t ms = 777;
  assert(sleepPosition(2, b, ms) == R::NotFound && !ms);
  MediaRef fresh = 0;
  assert(grantLocal(3, "/Music/tone.mp3", fresh) == R::Ok && fresh != a);
  assert(sleepPosition(3, fresh, ms) == R::Ok && ms == saved && play(3, &fresh, 1, id, 0, ms) == R::Ok);
  revokeOwner(1);
  assert(state().session == id);
  ownerExited(3);
  assert(backgroundSession() == id && !backgroundVolumeKey(keySession, -25) && voice::outputVolume() == 55);
  assert(revokeLocal(1, fresh) == R::Denied && state().session == id);
  assert(setVoiceUse(true, false) == R::Ok && state().phase == P::Interrupted);
  assert(revokeLocal(3, fresh) == R::Ok && setVoiceUse(false, false) == R::Ok);
  assert(!sim::files && !state().session && !backgroundPlaying());
  assert(play(3, &fresh, 1, id) == R::NotFound && !id);
  // Same path & size & mtime, changed bytes: verify AGAIN on the actual handle at open.
  {
    std::fstream f(sim::root + "/Music/other.mp3", std::ios::in | std::ios::out | std::ios::binary);
    f.put('X');
  }
  assert(play(2, &b, 1, id) == R::Denied && !id && !sim::files);
  revokeOwner(2);
  assert(grantLocal(4, "/Music/short.wav", shortSong) == R::Ok);
  assert(play(4, &shortSong, 1, id) == R::Ok);
  ownerExited(4);
  eventually([] { return !state().session; });
  assert(!sim::files && !backgroundPlaying());
  {
    std::lock_guard lock(sim::queue->m);
    sim::shutdown = true;
    sim::queue->cv.notify_one();
  }
  sim::worker.join();
  puts(
      "PASS host adapter: real file/PCM, 1024-track detached EOF, stale UI, focus, route loss, checkpoint, regrant, "
      "synchronous revoke");
}
