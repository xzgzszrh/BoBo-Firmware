// INT regression (2.6): the system player picker (src/apps/OfficialMusicPicker.cpp) must never close a
// HalFile it did not open. The real HalFile::close() asserts impl != nullptr (lib/hal/HalStorage.cpp);
// the picker used to call directory_.close() on its default-constructed member as the first thing of
// onEnter() -> loadPage(0), so entering 系统播放 crashed the 4.7 board. picker_fixture.h's HalFile::close()
// now asserts the same way. Scenarios: no /Music (enter, every paging input, exit), empty /Music,
// /Music with two pages (page forward and back, exit), exit while the folder is still being read.
#include <I18n.h>

#include <cstdio>

#include "apps/OfficialMusic.h"
#include "audio/LocalPlayback.h"
#include "picker_fixture.h"

// No playback is expected in any scenario: every call is counted and refused.
namespace bobo::audio::playback {
unsigned calls = 0;
Result grantLocal(OwnerId, std::string_view, uint64_t, uint32_t, MediaRef& ref) {
  ++calls;
  ref = 0;
  return Result::Denied;
}
Result sleepPosition(OwnerId, MediaRef, uint32_t& ms) {
  ++calls;
  ms = 0;
  return Result::NotFound;
}
Result play(OwnerId, const MediaRef*, size_t, PlaybackId& id, size_t, uint32_t) {
  ++calls;
  id = 0;
  return Result::Denied;
}
Result control(OwnerId, PlaybackId, PlaybackCommand, size_t) {
  ++calls;
  return Result::Denied;
}
Result query(OwnerId, PlaybackId, Snapshot&) {
  ++calls;
  return Result::NotFound;
}
void ownerExited(OwnerId) {}
void revokeOwner(OwnerId) {}
}  // namespace bobo::audio::playback

int main() {
  namespace m = bobo::audio::playback;
  using B = MappedInputManager::Button;
  GfxRenderer gfx;
  MappedInputManager input;
  std::unique_ptr<Activity> picker;
  auto paint = [&] { picker->render(RenderLock{}); };
  auto press = [&](B b) {
    input.btn = static_cast<int>(b);
    picker->loop();
    input.btn = -1;
    paint();
  };
  auto tapY = [&](int y) {
    input.yTap = y;
    picker->loop();
    input.yTap = -1;
    paint();
  };
  auto scan = [&] {
    for (int i = 0; i < 6; ++i) picker->loop();
    paint();
  };
  auto tap = [&](const char* label) {
    assert(gfx.labels.count(label));
    tapY(gfx.labels.at(label));
  };

  for (auto lang : {Language::ZH_CN, Language::EN}) {
    I18N.setLanguage(lang);

    // 1. No /Music on the card: enter, every paging input, Back, exit.
    Storage.musicMissing = true;
    listing.clear();
    picker = apps::officialmusic::makePicker(gfx, input);
    picker->onEnter();
    paint();
    assert(gfx.labels.count(tr(STR_MEDIA_NO_FOLDER)));
    for (B b : {B::Down, B::Up, B::Right, B::Left, B::Confirm}) press(b);
    for (int y : {0, 150, 300, 450, 700}) tapY(y);
    press(B::Back);
    picker->onExit();
    picker.reset();

    // 2. Empty /Music: scan to the end, paging inputs, exit.
    Storage.musicMissing = false;
    picker = apps::officialmusic::makePicker(gfx, input);
    picker->onEnter();
    scan();
    assert(gfx.labels.count(tr(STR_MEDIA_EMPTY)));
    for (B b : {B::Down, B::Confirm}) press(b);
    picker->onExit();
    picker.reset();

    // 3. Two pages of tracks: page forward and back (each page reopens the folder), exit.
    for (int i = 0; i < 12; ++i) listing.push_back({"t" + std::to_string(10 + i) + ".mp3"});
    picker = apps::officialmusic::makePicker(gfx, input);
    picker->onEnter();
    scan();
    assert(gfx.labels.count("t10.mp3"));
    tap(tr(STR_CLOUD_NEXT));
    scan();
    assert(gfx.labels.count("t15.mp3") && !gfx.labels.count("t10.mp3"));
    tap(tr(STR_CLOUD_PREV));
    scan();
    assert(gfx.labels.count("t10.mp3"));
    picker->onExit();
    picker.reset();

    // 4. Exit while the folder is still being read (the open handle is closed once): ten unsupported
    // entries first, so the first slice of 8 finds nothing and the picker is still loading.
    listing.insert(listing.begin(), 10, Node{"notes.txt"});
    picker = apps::officialmusic::makePicker(gfx, input);
    picker->onEnter();
    picker->loop();
    paint();
    assert(gfx.labels.count(tr(STR_MEDIA_READING)));
    picker->onExit();
    picker.reset();
  }
  assert(m::calls == 0);
  std::puts("PASS 系统播放 picker: no /Music, empty /Music, two pages, exit mid-scan; never closes an unopened HalFile");
}
