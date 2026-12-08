#include <bobo/storage.h>
#include <bobo/time.h>
#include <I18n.h>
#include <Memory.h>
#include <algorithm>
#include <array>
#include <cstring>

#include "OfficialMusic.h"
#include "activities/Activity.h"
#include "activities/apps/PodcastActivity.h"
#include "audio/LocalDecoder.h"
#include "audio/LocalPlayback.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
// The standalone host music test links only the music service. Firmware always
// requires the native browser at link time; no fallback to an ELF handler.
#ifndef ARDUINO
namespace media::podcast {
bool openBrowser(GfxRenderer&, MappedInputManager&) __attribute__((weak));
}
#endif

namespace apps::officialmusic {
namespace {
namespace media = bobo::audio::playback;
using namespace bobo::svc;
constexpr int kPage = 5;
struct Item {
  std::string name;
  uint64_t size = 0;
  uint32_t modified = 0;
  bool folder = false;
};

// Private range of host-issued incarnations for this device-local SYSTEM picker.
// No ELF, identity string, static owner or saved state can supply/recover one.
OwnerId allocateOwner() {
  static OwnerId last = 0x7fffffffU;  // main task only; fail closed at exhaustion
  return last == UINT32_MAX ? 0 : ++last;
}

StrId errorKey(Result r) {
  switch (r) {
    case Result::Busy:
      return StrId::STR_MEDIA_BUSY;
    case Result::NotFound:
      return StrId::STR_MEDIA_CHANGED;
    case Result::NoSpace:
      return StrId::STR_MEDIA_NO_SPACE;
    case Result::Denied:
      return StrId::STR_MEDIA_DENIED;
    case Result::Unsupported:
      return StrId::STR_MEDIA_UNSUPPORTED;
    case Result::NotReady:
      return StrId::STR_MEDIA_NOT_READY;
    case Result::Invalid:
      return StrId::STR_MEDIA_INVALID;
    default:
      return StrId::STR_MEDIA_READ_ERROR;
  }
}

// Native system activity, not an extension of the ELF resolver. No file name,
// handle or index arrives from the ELF. Grant only after an actual selection
// of a displayed item (or the explicitly labelled group of displayed files).
class Picker final : public Activity {
 public:
  Picker(GfxRenderer& r, MappedInputManager& i) : Activity("OfficialMusicPicker", r, i) {}
  void onEnter() override {
    Activity::onEnter();
    loadPage(0);
  }
  void onExit() override {
    if (directory_) directory_.close();  // HalFile::close() asserts on a handle that was never opened
    if (owner_) media::ownerExited(owner_);  // no Stop: decoder, grants and focus live in the host
    owner_ = id_ = 0;
    Activity::onExit();
  }

  void loop() override {
    // Drop rather than replay taps during waveform/page changes: an old row
    // must not grant the different file occupying that row on the new page.
    RenderLock guard(RenderLock::Mode::Try);
    if (!guard.ownsLock()) return;
    using B = MappedInputManager::Button;
    if (mappedInput.wasReleased(B::Back)) {
      if (id_ || folder_ == "/Music")
        finish();
      else {
        folder_.resize(folder_.rfind('/'));
        loadPage(0);
      }
      return;
    }
    if (loading_) {
      if (presented_ && podcastEntry()) {
        int x = 0, y = 0;
        if (mappedInput.wasReleased(B::Confirm) || (mappedInput.wasScreenTapped(x, y) && y >= top() && y < top() + rowH())) {
          activate(0);
          return;
        }
      }
      scanStep();
      return;
    }
    if (id_ && bobo::time::millis() - polledAt_ >= 1000) refreshSession();
    if (!presented_) return;  // never interpret a tap against a page not yet displayed
    const int rows = rowCount();
    if (!rows) return;
    int x = 0, y = 0;
    if (mappedInput.wasScreenTapped(x, y)) {
      const int offset = y - top();
      if (offset >= 0 && offset < rows * rowH()) activate(offset / rowH());
    } else if (mappedInput.wasReleased(B::Confirm))
      activate(selected_);
    else if (mappedInput.wasReleased(B::Up) || mappedInput.wasReleased(B::Left))
      select((selected_ + rows - 1) % rows);
    else if (mappedInput.wasReleased(B::Down) || mappedInput.wasReleased(B::Right))
      select((selected_ + 1) % rows);
  }

  void render(RenderLock&&) override {
    const auto& m = UITheme::getInstance().getMetrics();
    const int w = renderer.getScreenWidth(), side = m.contentSidePadding;
    renderer.clearScreen();
    GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, tr(STR_MEDIA_PLAYER));
    auto line = [&](int y, const char* text, int font, bool black = true) {
      const auto clipped = renderer.truncatedText(font, text, w - 2 * (side + side / 4));
      renderer.drawText(font, side + side / 4, y, clipped.c_str(), black);
    };
    line(top() - rowH(), id_ ? snap_.title : folder_.c_str(), UI_10_FONT_ID);
    const int rows = rowCount();
    for (int i = 0; i < rows; ++i) {
      const int y = top() + rowH() * i;
      if (i == selected_) renderer.fillRect(side, y, w - 2 * side, rowH(), true);
      line(y + (rowH() - renderer.getLineHeight(UI_10_FONT_ID)) / 2, rowLabel(i).c_str(), UI_10_FONT_ID,
           i != selected_);
    }
    if (loading_ || note_ != StrId::_COUNT)
      line(top() + rowH() * 8, loading_ ? tr(STR_MEDIA_READING) : I18N.get(note_), SMALL_FONT_ID);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    presented_ = !loading_ || podcastEntry();
  }

 private:
  int rowH() const {
    return (renderer.getScreenHeight() - UITheme::getInstance().getMetrics().topPadding -
            UITheme::getInstance().getMetrics().headerHeight) /
           11;
  }
  int top() const {
    const auto& m = UITheme::getInstance().getMetrics();
    return m.topPadding + m.headerHeight + rowH();
  }
  void invalidate() {
    presented_ = false;
    requestUpdate();
  }
  void select(int i) {
    selected_ = i;
    invalidate();
  }
  void loadPage(unsigned page) {
    // The first page runs on a default-constructed directory_: closing it would assert (INT 2.6 crash).
    if (directory_) directory_.close();
    page_ = page;
    skip_ = page * kPage;
    count_ = files_ = selected_ = 0;
    more_ = false;
    note_ = StrId::_COUNT;
    directory_ = bobo::storage::open(folder_.c_str(), O_RDONLY);
    loading_ = directory_ && directory_.isDirectory();
    if (!loading_) {
      if (directory_) directory_.close();
      note_ = StrId::STR_MEDIA_NO_FOLDER;
    }
    invalidate();
  }
  void scanStep() {
    // No unbounded traversal, recursion or library-sized allocation. Yield to
    // Back between small slices even in directories full of unsupported files.
    bool eof = false;
    for (unsigned n = 0; n < 8; ++n) {
      bobo::storage::File file = directory_.openNextFile();
      if (!file) {
        eof = true;
        break;
      }
      char name[256]{};
      const auto len = file.getName(name, sizeof(name));
      if (!len || len >= sizeof(name) - 1 || name[len] || std::strlen(name) != len || std::strchr(name, '/')) continue;
      const auto path = folder_ + "/" + name;
      if (validatePlaybackMedia({MediaKind::Sd, path, {}}) != Result::Ok) continue;
      const bool folder = file.isDirectory();
      if (!folder && media::formatOf(name) == media::Format::Unsupported) continue;
      if (skip_) {
        --skip_;
        continue;
      }
      if (count_ == kPage) {
        more_ = true;
        break;
      }
      items_[count_++] = {name, folder ? 0 : file.fileSize64(), folder ? 0U : file.modificationTime(), folder};
      if (!folder) ++files_;
    }
    if (!eof && !more_) return;
    loading_ = false;
    if (directory_) directory_.close();
    if (!count_) note_ = StrId::STR_MEDIA_EMPTY;
    invalidate();
  }

  bool podcastEntry() const {
#ifndef ARDUINO
    if (!::media::podcast::openBrowser) return false;
#endif
    return !id_ && !page_ && folder_ == "/Music";
  }
  int rowCount() const {
    if (loading_) return podcastEntry();
    if (id_) return snap_.state.count > 1 ? 4 : 2;
    return podcastEntry() + count_ + (files_ > 1) + (page_ > 0) + more_;
  }
  std::string rowLabel(int row) const {
    if (id_) {
      if (!row) return snap_.state.phase == PlaybackPhase::Paused ? tr(STR_POMO_RESUME) : tr(STR_POMO_PAUSE);
      return row == 1 ? tr(STR_MEDIA_STOP) : row == 2 ? tr(STR_MEDIA_PREV_TRACK) : tr(STR_MEDIA_NEXT_TRACK);
    }
    if (podcastEntry() && row-- == 0) return tr(STR_PODCAST_CATALOG);
    if (row < count_) return items_[row].folder ? items_[row].name + "/" : items_[row].name;
    row -= count_;
    if (files_ > 1 && row-- == 0) return tr(STR_MEDIA_PLAY_PAGE);
    return page_ && row == 0 ? tr(STR_CLOUD_PREV) : tr(STR_CLOUD_NEXT);
  }
  void activate(int row) {
    if (id_) {
      PlaybackCommand cmd = PlaybackCommand::Stop;
      size_t index = 0;
      if (row == 0)
        cmd = snap_.state.phase == PlaybackPhase::Paused ? PlaybackCommand::Resume : PlaybackCommand::Pause;
      else if (row >= 2) {
        cmd = PlaybackCommand::Select;
        const int n = snap_.state.count;
        if (!n) return;
        index = (snap_.state.index + (row == 2 ? n - 1 : 1)) % n;
      }
      const auto r = media::control(owner_, id_, cmd, index);
      if (r == Result::Ok && cmd == PlaybackCommand::Stop) {
        endSession();
        return;
      }
      refreshSession();
      if (r != Result::Ok) {
        note_ = errorKey(r);
        invalidate();
      }
      return;
    }
    if (podcastEntry() && row-- == 0) {
      if (!::media::podcast::openBrowser(renderer, mappedInput)) note_ = StrId::STR_PODCAST_OPEN_ERROR;
      invalidate();
      return;
    }
    if (row < count_) {
      if (items_[row].folder) {
        folder_ += "/" + items_[row].name;
        loadPage(0);
      } else
        playRows(row, row + 1, /*singleTrack=*/true);
      return;
    }
    row -= count_;
    if (files_ > 1 && row-- == 0) {
      playRows(0, count_, /*singleTrack=*/false);
      return;
    }
    loadPage(page_ && !row ? page_ - 1 : page_ + 1);
  }
  void playRows(int first, int end, bool singleTrack) {
    const OwnerId owner = allocateOwner();
    MediaRef refs[kPage]{};
    unsigned n = 0;
    Result r = owner ? Result::Ok : Result::NoSpace;
    for (int i = first; r == Result::Ok && i < end; ++i) {
      const Item& item = items_[i];
      if (item.folder) continue;
      const auto path = folder_ + "/" + item.name;
      r = media::grantLocal(owner, path, item.size, item.modified, refs[n]);
      if (r == Result::Ok) ++n;
    }
    PlaybackId session = 0;
    if (r == Result::Ok) {
      uint32_t ms = 0;
      const bool resume = singleTrack && media::sleepPosition(owner, refs[0], ms) == Result::Ok;
      r = media::play(owner, refs, n, session, 0, resume ? ms : 0);
    }
    if (r != Result::Ok) {
      if (owner) media::revokeOwner(owner);  // remove this attempt's unqueued/partial grants only
      note_ = errorKey(r);
    } else {
      owner_ = owner;
      id_ = session;
      selected_ = 0;
      refreshSession();
    }
    invalidate();
  }
  void endSession() {
    media::revokeOwner(owner_);  // no future requests use this incarnation
    owner_ = id_ = 0;
    selected_ = 0;
    note_ = StrId::STR_MEDIA_ENDED;
    invalidate();
  }
  void refreshSession() {
    polledAt_ = bobo::time::millis();
    media::Snapshot next{};
    const auto r = media::query(owner_, id_, next);
    if (r == Result::NotFound || r == Result::Denied) {
      endSession();
      return;
    }
    if (r != Result::Ok) {
      note_ = errorKey(r);
      invalidate();
      return;
    }
    if (next.state.session == snap_.state.session && next.state.phase == snap_.state.phase &&
        next.state.index == snap_.state.index && next.state.route == snap_.state.route)
      return;
    snap_ = next;
    note_ = next.state.phase == PlaybackPhase::Interrupted ? StrId::STR_MEDIA_INTERRUPTED
            : next.state.phase == PlaybackPhase::Paused    ? StrId::STR_POMO_PAUSED
            : next.state.route == PlaybackRoute::Headset   ? StrId::STR_MEDIA_HEADSET
                                                           : StrId::STR_MEDIA_SPEAKER;
    invalidate();
  }

  std::string folder_ = "/Music";
  bobo::storage::File directory_;
  std::array<Item, kPage> items_{};
  unsigned page_ = 0, skip_ = 0;
  int count_ = 0, files_ = 0, selected_ = 0;
  bool more_ = false, loading_ = false, presented_ = false;
  StrId note_ = StrId::_COUNT;
  OwnerId owner_ = 0;
  PlaybackId id_ = 0;
  media::Snapshot snap_{};
  uint32_t polledAt_ = 0;
};
}  // namespace

std::unique_ptr<Activity> makePicker(GfxRenderer& renderer, MappedInputManager& input) {
  return makeUniqueNoThrow<Picker>(renderer, input);
}
}  // namespace apps::officialmusic
