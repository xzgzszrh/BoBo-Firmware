#include "PlaybackService.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace bobo::svc;
using C = PlaybackCommand;
using P = PlaybackPhase;
using R = Result;
using Route = PlaybackRoute;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr); std::abort(); } } while (false)

namespace {
constexpr OwnerId alice = 17, bob = 18;
struct Catalog final : PlaybackCatalog {
  PlaybackMedia entries[2] = {{MediaKind::Sd, "/Music/专辑/一.wav", {}},
                              {MediaKind::Https, "https://media.example/album/two.mp3", "media.example"}};
  OwnerId grantedOwner = alice;
  bool remoteGrant = true;
  Result resolve(OwnerId owner, MediaRef ref, PlaybackMedia& out) override {
    if (owner != grantedOwner) return R::Denied;
    if (ref < 1 || ref > 2) return R::NotFound;
    out = entries[ref - 1];
    if (!remoteGrant) out.allowedHttpsHost = {};
    return R::Ok;
  }
};
struct Sink final : PlaybackOutput {
  unsigned starts = 0, releases = 0;
  uint32_t ticket = 0, from = 0, bookmark = 731;
  bool active = false;
  std::string path;
  Route route = Route::Speaker;
  Result result = R::Ok;

  Result start(const PlaybackMedia& m, uint32_t ms, uint32_t run, Route& actual) override {
    CHECK(!active && run > ticket);
    ++starts;
    ticket = run;
    path = m.locator;
    from = ms;
    actual = route;
    active = result == R::Ok;
    return result;
  }
  uint32_t release() override {
    CHECK(active);  // No double close; in particular, never close the recorder's output.
    active = false;
    ++releases;
    return bookmark;
  }
};
struct Fixture {
  Catalog catalog;
  Sink sink;
  PlaybackService svc{catalog, &sink};
  PlaybackId id = 0;
  void play() {
    MediaRef refs[] = {1, 2};  // Deliberately doesn't outlive this method.
    CHECK(svc.play(alice, refs, 2, id) == R::Ok && id > 0);
    CHECK(sink.active && sink.path == catalog.entries[0].locator && sink.from == 0);
  }
  Result cmd(C c, size_t index = 0) { return svc.control(alice, id, c, index); }
  void state(P phase, size_t index) const {
    const auto s = svc.nowPlaying();
    CHECK(s.phase == phase && s.index == index && s.session == (phase == P::Idle ? 0 : id));
    CHECK(s.count == (phase == P::Idle ? 0 : 2));
    CHECK((phase == P::Playing) == sink.active);
    CHECK(s.route == (sink.active ? sink.route : Route::None));
  }
};

void admission() {
  Fixture f;
  PlaybackId id = 999;
  const MediaRef q[] = {1, 2};
  CHECK(f.svc.play(0, q, 1, id) == R::Invalid && !id);
  CHECK(f.svc.play(alice, nullptr, 1, id) == R::Invalid);
  CHECK(f.svc.play(alice, q, 0, id) == R::Invalid);
  CHECK(f.svc.play(alice, q, PlaybackService::kMaxTracks + 1, id) == R::NoSpace);
  CHECK(f.svc.play(bob, q, 1, id) == R::Denied);
  for (MediaRef invalid : {0u, 99u}) {
    const MediaRef bad[] = {1, invalid};
    CHECK(f.svc.play(alice, bad, 2, id) == (invalid ? R::NotFound : R::Invalid));
  }
  f.catalog.remoteGrant = false;
  CHECK(f.svc.play(alice, q, 2, id) == R::Denied && !id && !f.sink.starts);
  f.catalog.remoteGrant = true;
  f.play();
  CHECK(f.svc.play(bob, q, 1, id) == R::Busy && !id);
  PlaybackSnapshot s;
  CHECK(f.svc.query(alice, f.id, s) == R::Ok && s.session == f.id);
  CHECK(f.svc.query(bob, f.id, s) == R::Denied && !s.session);
  CHECK(f.svc.control(0, f.id, C::Stop) == R::Invalid && f.svc.control(bob, f.id, C::Stop) == R::Denied);
  CHECK(f.svc.systemControl(0, C::Stop) == R::Invalid && f.svc.systemControl(f.id + 1, C::Stop) == R::NotFound);
  const auto old = f.id;
  CHECK(f.cmd(C::Stop) == R::Ok);
  f.play();
  CHECK(f.id != old && f.svc.control(alice, old, C::Pause) == R::NotFound);
  f.state(P::Playing, 0);
}

void mediaPolicy() {
  Fixture f;
  auto reject = [&](PlaybackMedia m) {
    PlaybackId id = 1;
    MediaRef refs[] = {1, 2};
    f.catalog.entries[1] = m;
    CHECK(f.svc.play(alice, refs, 2, id) != R::Ok && !id && !f.sink.starts);
    f.state(P::Idle, 0);
  };
  for (auto path : {"Music/a", "/Music", "/Music/", "/Musical/a", "/.bobo/file", "/Music/../a", "/Music/a//b",
                    "/Music/.hidden/a", "/Music/a /b", "/Music/BOBO~1/a", "/Music/\\a", "/Music/a\nb", "/Music/a/",
                    "/Music/%2f", "/Music/\xc0\xaf", "/Music/\xed\xa0\x80", "/Music/\xf4\x90\x80\x80"}) {
    reject({MediaKind::Sd, path, {}});
  }
  const std::string tooLong = "/Music/" + std::string(249, 'a');
  reject({MediaKind::Sd, tooLong, {}});
  reject({MediaKind::Sd, std::string_view("/Music/a\0b", 10), {}});
  for (auto url : {"http://media.example/a", "file:///Music/a", "https://media.example", "https://media.example/",
                   "https://media.example.evil/a", "https://MEDIA.example/a", "https://user@media.example/a",
                   "https://media.example:443/a", "https://media.example/%2e", "https://media.example/a?token=x",
                   "https://media.example/a#f", "https://media.example/../a", "https://media.example/\\foo"}) {
    reject({MediaKind::Https, url, "media.example"});
  }
  reject({MediaKind::Https, "https://127.0.0.1/a", "127.0.0.1"});
  reject({MediaKind::Https, "https://media.example/a", {}});
  reject({static_cast<MediaKind>(99), "/Music/a", {}});
}

void noOutput() {
  Fixture f;
  PlaybackService absent(f.catalog);
  MediaRef q = 1;
  PlaybackId id = 999;
  CHECK(absent.play(alice, &q, 1, id) == R::Unsupported && !id && absent.nowPlaying().phase == P::Idle);
  for (R error : {R::Unsupported, R::NotReady, R::NoSpace, R::Busy}) {
    f.sink.result = error;
    CHECK(f.svc.play(alice, &q, 1, id) == error && !id);
    f.state(P::Idle, 0);
  }
  f.sink.result = R::Ok;
  f.sink.route = Route::None;
  CHECK(f.svc.play(alice, &q, 1, id) == R::NotReady && !id && f.sink.releases == 1);
  f.state(P::Idle, 0);
}

void focusAndIntent() {
  Fixture f;
  f.play();
  auto focus = [&](bool a, bool c) { CHECK(f.svc.setVoiceUse(a, c) == R::Ok); };
  focus(true, false); focus(true, false); focus(true, true); focus(false, true);
  f.state(P::Interrupted, 0);
  CHECK(f.sink.releases == 1 && f.sink.starts == 1);
  f.sink.route = Route::Headset;
  focus(false, false); focus(false, false);
  f.state(P::Playing, 0);
  CHECK(f.sink.starts == 2 && f.sink.from == f.sink.bookmark);

  focus(false, true);
  CHECK(f.cmd(C::Pause) == R::Ok && f.cmd(C::Resume) == R::Busy);
  focus(false, false);
  f.state(P::Paused, 0);
  focus(true, false); focus(false, false);  // Paused before a second interruption: still no restart.
  CHECK(f.sink.starts == 2 && f.cmd(C::Resume) == R::Ok);

  const auto old = f.sink.ticket;
  focus(true, false);
  CHECK(f.cmd(C::Select, 2) == R::Invalid);
  CHECK(f.cmd(C::Select, 1) == R::Ok);
  focus(false, false);
  f.state(P::Paused, 1);
  CHECK(f.sink.starts == 3 && f.cmd(C::Resume) == R::Ok);
  CHECK(f.sink.from == 0 && f.sink.path == f.catalog.entries[1].locator);
  CHECK(f.svc.outputEnded(old, R::Ok) == R::NotFound);
  f.state(P::Playing, 1);

  focus(true, false);
  CHECK(f.cmd(C::Stop) == R::Ok);
  MediaRef q = 1;
  CHECK(f.svc.play(alice, &q, 1, f.id) == R::Busy && !f.id);
  focus(false, false);
  f.state(P::Idle, 0);
}

void failedRestart() {
  Fixture f;
  f.play();
  f.catalog.remoteGrant = false;
  CHECK(f.cmd(C::Select, 1) == R::Denied);
  f.state(P::Playing, 0);  // Admission failure did not release the old route.
  f.catalog.remoteGrant = true;
  f.sink.result = R::NotReady;
  CHECK(f.cmd(C::Select, 1) == R::NotReady);
  f.state(P::Paused, 1);  // Old output has stopped: don't claim it is playing either track.
  f.sink.result = R::Ok;
  CHECK(f.cmd(C::Resume) == R::Ok && f.sink.from == 0);
  CHECK(f.svc.setVoiceUse(true, false) == R::Ok);
  f.catalog.remoteGrant = false;
  CHECK(f.svc.setVoiceUse(false, false) == R::Denied);
  f.catalog.remoteGrant = true;
  CHECK(f.svc.setVoiceUse(false, false) == R::Ok && f.sink.starts == 3);
  f.state(P::Paused, 1);
  CHECK(f.cmd(C::Resume) == R::Ok);
  CHECK(f.svc.outputEnded(f.sink.ticket, R::NotReady) == R::NotReady);
  f.state(P::Paused, 1);
}

void backgroundLifetime() {
  Fixture f;
  f.play();
  f.svc.ownerExited(bob);
  CHECK(f.cmd(C::Resume) == R::Ok);
  f.svc.ownerExited(alice);
  f.svc.ownerExited(alice);
  CHECK(f.cmd(C::Stop) == R::Denied);
  f.state(P::Playing, 0);
  CHECK(f.svc.setVoiceUse(true, false) == R::Ok && f.svc.setVoiceUse(false, false) == R::Ok);
  CHECK(f.svc.systemControl(f.id, C::Pause) == R::Ok && f.svc.systemControl(f.id, C::Resume) == R::Ok);
  const auto first = f.sink.ticket;
  CHECK(f.svc.outputEnded(first, R::Ok) == R::Ok);
  f.state(P::Playing, 1);
  CHECK(f.sink.path == f.catalog.entries[1].locator && f.sink.from == 0);
  CHECK(f.svc.outputEnded(first, R::Ok) == R::NotFound);
  CHECK(f.svc.outputEnded(f.sink.ticket, R::Ok) == R::Ok);
  f.state(P::Idle, 0);
}

void policyRevocation() {
  for (const bool detach : {false, true}) {
    for (const bool interrupted : {false, true}) {
      Fixture f;
      f.play();
      CHECK(f.cmd(C::Select, 1) == R::Ok);  // Revoke a real, already acquired stream, not just a future ref.
      if (detach) f.svc.ownerExited(alice);
      if (interrupted) CHECK(f.svc.setVoiceUse(true, false) == R::Ok);
      const auto oldId = f.id, oldRun = f.sink.ticket;
      CHECK(f.svc.revoke(0, oldId) == R::Invalid && f.svc.revoke(alice, 0) == R::Invalid);
      CHECK(f.svc.revoke(bob, oldId) == R::NotFound && f.svc.revoke(alice, oldId + 1) == R::NotFound);
      f.state(interrupted ? P::Interrupted : P::Playing, 1);
      f.catalog.remoteGrant = false;
      CHECK(f.svc.revoke(alice, oldId) == R::Ok);
      f.state(P::Idle, 0);
      CHECK(f.sink.releases == 2 && f.svc.outputEnded(oldRun, R::Ok) == R::NotFound);
      CHECK(f.svc.setVoiceUse(false, false) == R::Ok && f.sink.starts == 2);
      CHECK(f.svc.revoke(alice, oldId) == R::NotFound);

      f.catalog.grantedOwner = bob;
      const MediaRef local = 1;
      CHECK(f.svc.play(bob, &local, 1, f.id) == R::Ok && f.id != oldId);
      CHECK(f.svc.revoke(alice, oldId) == R::NotFound && f.svc.revoke(bob, oldId) == R::NotFound);
      CHECK(f.svc.revoke(alice, f.id) == R::NotFound && f.svc.outputEnded(oldRun, R::Ok) == R::NotFound);
      CHECK(f.svc.nowPlaying().phase == P::Playing && f.sink.active && f.sink.starts == 3);
    }
  }
}
}  // namespace

int main() {
  admission(); mediaPolicy(); noOutput(); focusAndIntent(); failedRestart(); backgroundLifetime(); policyRevocation();
  std::printf("PASS admission, media policy, absent/failed output, voice intent, restart failure, background lifetime, policy revocation\n"
              "host sizeof PlaybackService=%zu, PlaybackSnapshot=%zu bytes\n", sizeof(PlaybackService), sizeof(PlaybackSnapshot));
}
