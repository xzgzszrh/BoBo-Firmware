#include <fstream>
#include <future>
#include <iterator>

#include "audio/BluetoothAudio.h"
#include "audio/LocalPlayback.h"
#include "media/RadioPlayback.h"
#include "media/RadioWire.h"

namespace bobo::net::wifi {
bool connected() { return stationtest::wifi; }
}

using namespace bobo::audio::playback;
using namespace stationtest;
using media::radio::playStation;
namespace {
std::string mp3;
std::atomic<unsigned> resolves{0}, dns{0}, gets{0}, firstGets{0};
std::atomic<bool> holdResolve{false}, holdDns{false}, holdRead{false}, reading{false}, eof{false};
std::atomic<bool> cancelled{false};
struct Socket {
  size_t at = 0;
  bool header = true;
};
template <class F>
void until(F f) {
  for (unsigned i = 0; i != 2000 && !f(); ++i) std::this_thread::sleep_for(2ms);
  assert(f());
}
auto tune(const char* name = "radio.one") {
  const auto gen = generation.load();
  return std::async(std::launch::async, [=] { return playStation(name, gen, cancelled); });
}
Result join(std::future<Result>& f) {
  assert(f.wait_for(4s) == std::future_status::ready);
  return f.get();
}
void quiet() {
  until([] { return !tasks && !wifiLeases && !allocations && !state().session; });
}
}  // namespace
namespace bt {
Mode mode() { return sim::headset ? Mode::Headset : Mode::Local; }
bool headsetConnected() { return sim::headset; }
}  // namespace bt
namespace bobocloud {
Result requestMediaSource(const std::string& id, uint32_t, media::sources::detail::Destination out) {
  assert(!onNet && std::this_thread::get_id() != sim::worker.get_id());
  ++resolves;
  while (holdResolve) std::this_thread::sleep_for(1ms);
  const std::string codec = id == "radio.aac" ? "aac" : "mp3";
  return media::sources::detail::decode(
      id, "{\"id\":\"" + id + "\",\"codec\":\"" + codec + "\",\"url\":\"https://radio.example.org/live/" + id + "\"}",
      out);
}
}  // namespace bobocloud
namespace media::radio::detail {
void* allocate(size_t n) {
  auto* p = malloc(n);
  if (p) ++allocations;
  return p;
}
void deallocate(void* p) {
  if (p) --allocations;
  free(p);
}
uint32_t clockMs() { return uint32_t(esp_timer_get_time() / 1000); }
Result Wire::open(const char* host) {
  assert(onNet && wifiLeases == 1 && !strcmp(host, "radio.example.org"));
  ++dns;
  while (holdDns) std::this_thread::sleep_for(1ms);
  tls = new Socket{};
  return Result::Ok;
}
Result Wire::send(const char* req, size_t len, SystemOutput& auth, uint32_t run, MediaRef ref) {
  const auto r = auth.permitRequest(run, ref);  // DNS/TLS finally completed
  if (r != Result::Ok) return r;
  std::string_view get(req, len);
  assert(get.find("Authorization:") == get.npos && get.find("GET /live/radio.") == 0);
  if (get.find("GET /live/radio.one ") == 0) ++firstGets;
  ++gets;
  return Result::Ok;
}
Result Wire::read(uint8_t* dst, size_t cap, size_t& n) {
  assert(onNet && tls);
  auto& s = *static_cast<Socket*>(tls);
  constexpr char head[] = "HTTP/1.0 200 OK\r\nContent-Type: audio/mpeg\r\n\r\n";
  n = 0;
  if (holdRead) {
    reading = true;
    while (holdRead) std::this_thread::sleep_for(1ms);
    reading = false;  // may now be returning to a revoked run
  }
  if (eof) return Result::Io;
  if (s.header) {
    n = sizeof(head) - 1;
    assert(n <= cap);
    memcpy(dst, head, n);
    s.header = false;
  } else {
    n = std::min({cap, size_t(512), mp3.size() - s.at});
    memcpy(dst, mp3.data() + s.at, n);
    s.at = (s.at + n) % mp3.size();
  }
  return Result::Ok;
}
void Wire::close() {
  delete static_cast<Socket*>(tls);
  tls = nullptr;
}
}  // namespace media::radio::detail
int main(int argc, char** argv) {
  assert(argc == 3);
  std::ifstream f(argv[2], std::ios::binary);
  mp3.assign(std::istreambuf_iterator<char>(f), {});
  mp3.erase(0, mp3.find(char(0xff)));  // a continuous sequence of real MPEG frames, not repeated ID3 tags
  assert(mp3.size() > 512);
  assert(playStation("episode.bad", generation, cancelled) == Result::Invalid);
  scope = 0;
  assert(playStation("radio.one", generation, cancelled) == Result::Denied);
  scope = 1;
  confirmed = false;
  assert(playStation("radio.one", generation, cancelled) == Result::Denied && !resolves && !sim::taskStarts);
  confirmed = true;
  assert(playStation("radio.aac", generation, cancelled) == Result::Unsupported && !dns);

  // Resolve can outlive Back, sleep, focus, a full round trip to a different account,
  // or a scope change before the generation increment is visible. No late worker/output opens.
  for (int mode = 0; mode < 5; ++mode) {
    auto before = resolves.load();
    holdResolve = true;
    auto a = tune();
    until([&] { return resolves != before; });
    if (mode == 0) cancelled = true;
    if (mode == 1) assert(saveForSleep() == Result::Ok);
    if (mode == 2) {
      assert(setVoiceUse(true, false) == Result::Ok);
      assert(setVoiceUse(false, false) == Result::Ok);
    }
    if (mode == 3) ++generation;
    if (mode == 4) ++scope;
    holdResolve = false;
    assert(join(a) != Result::Ok && !dns && !state().session && !sim::writes);
    cancelled = false;
  }
  failTask = true;
  assert(playStation("radio.one", generation, cancelled) == Result::NoSpace && !allocations && !dns);
  failTask = false;

  sim::root = argv[1];
  std::filesystem::create_directories(sim::root + "/Music");
  std::filesystem::copy_file(argv[2], sim::root + "/Music/song.mp3");
  MediaRef local = 0;
  PlaybackId sid = 0;
  assert(grantLocal(3, "/Music/song.mp3", local) == Result::Ok);
  sim::legacy = true;
  assert(playStation("radio.one", generation, cancelled) == Result::Busy && !dns);
  sim::legacy = false;
  assert(play(3, &local, 1, sid) == Result::Ok && sid);
  assert(playStation("radio.one", generation, cancelled) == Result::Busy && state().session == sid);
  assert(systemControl(sid, PlaybackCommand::Stop) == Result::Ok);
  const auto oldWrites = sim::writes.load();

  // One DNS call is stuck. Buffering holds exclusive media admission, not a fake Playing route.
  holdDns = true;
  auto a = tune();
  until([] { return dns != 0; });
  assert(!state().session && !backgroundPlaying() && !gets && sim::writes == oldWrites);
  assert(play(3, &local, 1, sid) == Result::Busy && !sid);
  auto b = tune("radio.two");  // revocation without waiting for the DNS task to return
  assert(join(a) != Result::Ok && !state().session && !gets && sim::writes == oldWrites);
  holdDns = false;
  assert(join(b) == Result::Ok && !firstGets && gets == 1 && sim::writes > oldWrites);
  auto playing = state();
  assert(playing.phase == PlaybackPhase::Playing && playing.route == PlaybackRoute::Speaker);
  assert(!strcmp(snapshot().title, "radio.two") && backgroundSession() == playing.session);
  assert(backgroundVolumeKey(playing.session, 5));

  assert(playStation("radio.aac", generation, cancelled) == Result::Unsupported && state().session == playing.session);
  holdRead = true;
  until([] { return reading.load(); });
  auto replacement = tune("radio.three");
  until([] { return !state().session; });
  const auto fenced = sim::writes.load();
  assert(gets == 1 && !backgroundPlaying() && !backgroundVolumeKey(playing.session, 5));
  holdRead = false;
  assert(join(replacement) == Result::Ok && gets == 2 && sim::writes > fenced);
  assert(state().session != playing.session && systemControl(playing, PlaybackCommand::Pause) == Result::NotFound);
  playing = state();
  assert(!strcmp(snapshot().title, "radio.three"));

  // Lost focus releases the device while a stale socket read is in flight. Late bytes must not
  // alter the PCM/device of the *next* local session. Focus release cannot resume a live URL.
  holdRead = true;
  until([] { return reading.load(); });
  assert(setVoiceUse(false, true) == Result::Ok && !state().session);
  assert(setVoiceUse(false, false) == Result::Ok && !state().session);
  assert(play(3, &local, 1, sid) == Result::Ok);
  holdRead = false;
  until([] { return !tasks; });
  assert(state().session == sid && systemControl(playing, PlaybackCommand::Pause) == Result::NotFound);
  assert(systemControl(sid, PlaybackCommand::Stop) == Result::Ok);

  // Distinct first DMA, stop at route loss/terminal IO/account/pause/sleep. No auto-resume,
  // stored stream bookmark, stale GET, post-stop writes or leaked pipe/worker stack references.
  for (int mode = 0; mode != 7; ++mode) {
    sim::headset = true;
    assert(playStation("radio.one", generation, cancelled) == Result::Ok);
    assert(state().route == PlaybackRoute::Headset && backgroundPlaying());
    auto current = state();
    auto nget = gets.load();
    if (mode == 0) ++generation;
    if (mode == 1) sim::headset = false;
    if (mode == 2) eof = true;
    if (mode == 3) assert(systemControl(current, PlaybackCommand::Pause) == Result::Ok);
    if (mode == 4)
      assert(saveForSleep() == Result::Ok && !std::filesystem::exists(sim::root + "/.bobo/media-position.v1"));
    if (mode == 5) confirmed = false;
    if (mode == 6) wifi = false;
    quiet();
    auto writes = sim::writes.load();
    std::this_thread::sleep_for(15ms);
    assert(sim::writes == writes && gets == nget && !backgroundSession());
    assert(systemControl(current, PlaybackCommand::Resume) == Result::NotFound);
    eof = false;
    confirmed = true;
    wifi = true;
  }
  revokeOwner(3);
  sim::shutdown = true;
  sim::queue->cv.notify_all();
  sim::worker.join();
  puts(
      "PASS radio: operator MP3 -> independent stream -> pipe -> exclusive resampled DMA; resolve races, late "
      "DNS/read, focus, switch, scope, loss, sleep and stale controls");
}
