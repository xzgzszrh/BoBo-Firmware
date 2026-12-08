#include <I18n.h>

#include <cstdio>

#include "apps/OfficialMusic.h"
#include "audio/LocalPlayback.h"
#include "picker_fixture.h"

// Real picker, image gate, path validation, queue, owner isolation and focus state.
// Only the hardware/storage and executor ports are test doubles; no audible-output claim.
namespace bobo::audio::playback {
struct TestCatalog : PlaybackCatalog {
  std::map<MediaRef, std::pair<OwnerId, std::string>> grants;
  MediaRef seq = 0;
  Result resolve(OwnerId owner, MediaRef ref, PlaybackMedia& out) override {
    auto it = grants.find(ref);
    if (it == grants.end() || it->second.first != owner) return Result::Denied;
    out = {MediaKind::Sd, it->second.second, {}};
    return Result::Ok;
  }
} catalog;
struct TestOutput : PlaybackOutput {
  unsigned starts = 0;
  uint32_t startMs = 0;
  Result start(const PlaybackMedia&, uint32_t ms, uint32_t, PlaybackRoute& route) override {
    startMs = ms;
    ++starts;
    route = PlaybackRoute::Headset;
    return Result::Ok;
  }
  uint32_t release() override { return 304; }
} output;
PlaybackService service{catalog, &output};
OwnerId lastOwner = 0;
Node* replaceAtGrant = nullptr;
Result grantLocal(OwnerId owner, std::string_view path, uint64_t size, uint32_t modified, MediaRef& ref) {
  if (replaceAtGrant) {
    ++replaceAtGrant->modified;  // same basename and size, after selection and before the grant opens the file
    replaceAtGrant = nullptr;
  }
  ref = 0;
  auto file = Storage.open(std::string(path).c_str(), O_RDONLY);
  if (!file || file.isDirectory() || file.fileSize64() != size || file.modificationTime() != modified)
    return Result::NotFound;
  ref = ++catalog.seq;
  lastOwner = owner;
  catalog.grants[ref] = {owner, std::string(path)};
  return Result::Ok;
}
unsigned bookmarkReads = 0;
constexpr uint32_t kSavedMs = 9876;
Result sleepPosition(OwnerId owner, MediaRef ref, uint32_t& ms) {
  ++bookmarkReads;
  PlaybackMedia media{};
  assert(catalog.resolve(owner, ref, media) == Result::Ok);  // only an already granted ref
  ms = kSavedMs;  // even if the lookup fails, the picker must start at zero
  return media.locator == "/Music/歌.wav" ? Result::Ok : Result::NotFound;
}
Result play(OwnerId owner, const MediaRef* refs, size_t count, PlaybackId& id, size_t first, uint32_t pos) {
  return service.play(owner, refs, count, id, first, pos);
}
Result control(OwnerId owner, PlaybackId id, PlaybackCommand cmd, size_t index) {
  return service.control(owner, id, cmd, index);
}
Result query(OwnerId owner, PlaybackId id, Snapshot& out) {
  auto r = service.query(owner, id, out.state);
  if (r == Result::Ok) std::strcpy(out.title, "Current");
  return r;
}
void ownerExited(OwnerId owner) { service.ownerExited(owner); }
void revokeOwner(OwnerId owner) {
  for (auto it = catalog.grants.begin(); it != catalog.grants.end();) {
    if (it->second.first == owner)
      it = catalog.grants.erase(it);
    else
      ++it;
  }
  service.revoke(owner, service.nowPlaying().session);
}
}  // namespace bobo::audio::playback

int main(int argc, char** argv) {
  namespace m = bobo::audio::playback;
  using namespace bobo::svc;
  using apps::officialmusic::matchesImage;
  assert(argc == 2 && std::strlen(argv[1]) == 64);
  uint8_t bytes[32];
  for (int i = 0; i < 32; ++i) {
    unsigned b = 0;
    assert(std::sscanf(argv[1] + 2 * i, "%2x", &b) == 1);
    bytes[i] = b;
  }
  assert(matchesImage("music", bytes) && !matchesImage("another", bytes));
  for (int i = 0; i < 32; ++i) {
    bytes[i] ^= 1;
    assert(!matchesImage("music", bytes));
    bytes[i] ^= 1;
  }

  char app[] = "music", dir[] = "/apps/music";
  using apps::officialmusic::LaunchArgs;
  LaunchArgs ordinary(app, dir, false);
  assert(ordinary.argc == 2 && ordinary.argv[0] == app && ordinary.argv[1] == dir && !ordinary.argv[2]);
  for (auto lang : {Language::EN, Language::ZH_TW, Language::ZH_CN}) {
    I18N.setLanguage(lang);
    LaunchArgs offer(app, dir, true);
    assert(offer.argc == MUSIC_PICKER_ARGC && !offer.argv[offer.argc]);
    assert(!strcmp(offer.argv[MUSIC_ARG_MARKER], MUSIC_PICKER_V2));
    assert(!strcmp(offer.argv[MUSIC_ARG_TITLE], lang == Language::EN ? "Music" : lang == Language::ZH_TW ? "音樂" : "音乐"));
    assert(!strcmp(offer.argv[MUSIC_ARG_SYSTEM], tr(STR_MEDIA_PLAYER)));
    assert(!strcmp(offer.argv[MUSIC_ARG_SYSTEM_HINT], tr(STR_MUSIC_BACKGROUND_HINT)));
    assert(!strcmp(offer.argv[MUSIC_ARG_CLASSIC], tr(STR_MUSIC_CLASSIC)));
    assert(!strcmp(offer.argv[MUSIC_ARG_CLASSIC_HINT], tr(STR_MUSIC_FOREGROUND_HINT)));
  }

  for (int i = 0; i < 11; ++i) listing.push_back({"ignored.txt"});
  for (const char* name : {".hidden.mp3", "a/b.wav", "../a.mp3", "FAT~1.wav", "a.flac"}) listing.push_back({name});
  listing.push_back({"album", true});
  for (const char* name : {"歌.wav", "a.MP3", "b.WaV", "c.mp3", "d.WAV"}) listing.push_back({name});
  GfxRenderer gfx;
  MappedInputManager input;
  auto picker = apps::officialmusic::makePicker(gfx, input);
  auto paint = [&] { picker->render(RenderLock{}); };
  auto scan = [&] {
    for (int i = 0; i < 6; ++i) picker->loop();
    paint();
  };
  auto tap = [&](const char* label) {
    assert(gfx.labels.count(label));
    input.yTap = gfx.labels.at(label);
    picker->loop();
    input.yTap = -1;
    paint();
  };
  auto& song = listing[listing.size() - 5];
  song.modified = 0;  // unknown FAT time is a value to compare, not a wildcard
  picker->onEnter();
  scan();
  assert(gfx.selectedLabel == "album/");
  input.btn = static_cast<int>(MappedInputManager::Button::Down);
  picker->loop();
  input.btn = -1;
  paint();
  assert(gfx.selectedLabel == "歌.wav");
  assert(gfx.labels.count("歌.wav") && !gfx.labels.count("FAT~1.wav") && !gfx.labels.count("../a.mp3"));
  assert(m::catalog.grants.empty());
  tap("下一页");
  scan();
  assert(gfx.labels.count("d.WAV"));
  tap("上一页");
  scan();
  I18N.setLanguage(Language::EN);
  paint();
  assert(gfx.labels.count("Play tracks on this page"));
  m::replaceAtGrant = &song;
  tap("歌.wav");
  assert(Storage.fileOpens == 1 && !m::replaceAtGrant && gfx.labels.count("File changed or playback ended"));
  assert(m::catalog.grants.empty() && !m::output.starts);
  --song.modified;
  I18N.setLanguage(Language::ZH_TW);
  paint();
  assert(gfx.labels.count("檔案已變更或播放已結束"));
  auto& second = listing[listing.size() - 4];
  ++second.size;  // the second file changed; the first grant must be discarded too
  tap("播放本頁所有曲目");
  assert(Storage.fileOpens == 3 && m::catalog.grants.empty() && !m::output.starts);
  --second.size;
  I18N.setLanguage(Language::ZH_CN);
  paint();
  tap("播放本页所有曲目");
  assert(m::service.nowPlaying().count == 4 && m::catalog.grants.size() == 4 && m::output.starts == 1);
  assert(!m::bookmarkReads && !m::output.startMs);  // a page queue never resumes a track bookmark
  tap("下一首");
  assert(m::service.nowPlaying().index == 1);
  tap("暂停");
  assert(m::service.nowPlaying().phase == PlaybackPhase::Paused);
  tap("继续");
  assert(m::service.nowPlaying().phase == PlaybackPhase::Playing);
  tap("停止");
  assert(m::catalog.grants.empty() && !m::service.nowPlaying().session);
  tap("a.MP3");
  assert(m::bookmarkReads == 1 && !m::output.startMs && m::service.nowPlaying().session);
  tap("停止");
  tap("歌.wav");
  assert(m::bookmarkReads == 2 && m::output.startMs == m::kSavedMs);
  auto active = m::service.nowPlaying().session;
  auto owner = m::lastOwner;
  picker->onExit();
  picker.reset();
  assert(m::service.detached() && m::service.nowPlaying().session == active);
  m::Snapshot snap;
  assert(m::query(owner, active, snap) == Result::Denied);
  const auto startsBeforeReopen = m::output.starts;
  picker = apps::officialmusic::makePicker(gfx, input);
  picker->onEnter();
  scan();
  assert(m::bookmarkReads == 2 && m::output.starts == startsBeforeReopen);
  tap("a.MP3");
  assert(m::lastOwner != owner && m::service.nowPlaying().session == active && m::catalog.grants.size() == 1);
  picker->onExit();
  m::revokeOwner(owner);
  assert(!m::service.nowPlaying().session);
  std::puts("PASS pin, enumeration, stamp on grant, paging, explicit queue, single-track resume, controls, detach, relaunch isolation");
}
