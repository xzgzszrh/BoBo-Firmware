#include "HuabaoActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>
#if BOBO_DISPLAY_INK4
#include <Bitmap.h>
#include <HalMemory.h>
#include <bobo/storage.h>
#include <bobo/time.h>
#endif

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "components/OptionPopup.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include "poster/PosterSync.h"
#include <bobo/time.h>
namespace chrome = ui::chrome;

namespace {

constexpr int kGap = ui::pick(8, 10);
constexpr int kSection = ui::pick(12, 15);
constexpr int kSegH = ui::pick(40, 50);
constexpr int kPillH = ui::pick(40, 50);
constexpr int kPillGap = ui::pick(10, 12);
constexpr int kChipH = ui::pick(34, 42);
constexpr int kRowH = ui::pick(56, 70);
constexpr int kRingGap = ui::pick(3, 4);
constexpr int kMarkPadX = ui::pick(6, 8);
constexpr int kMarkInset = ui::pick(6, 8);
constexpr int kFavDot = ui::pick(12, 15);
constexpr int kMinThumbH = ui::pick(150, 190);
constexpr int kMaxThumbH = ui::pick(330, 420);
constexpr int kDefaultCardH = ui::pick(150, 190);
constexpr int kGridCols = 3;
constexpr int kTwoRowsMinH = ui::pick(420, 540);
constexpr int kMaxThumbs = 14;
constexpr int kSettingRows = 7;
constexpr uint32_t kBannerMs = 3000;
constexpr int kNHours[] = {1, 2, 3, 6, 12, 24};
constexpr int kNHourCount = static_cast<int>(sizeof(kNHours) / sizeof(kNHours[0]));
constexpr int kHourChoices = 12;

int lineH(const GfxRenderer& r, const int font) { return r.getLineHeight(font); }

bool contains(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

StrId sleepModeLabel(const uint8_t mode) {
  switch (mode) {
    case CrossPointSettings::DARK:
      return StrId::STR_DARK;
    case CrossPointSettings::LIGHT:
      return StrId::STR_LIGHT;
    case CrossPointSettings::CUSTOM:
      return StrId::STR_CUSTOM;
    case CrossPointSettings::COVER:
      return StrId::STR_COVER;
    case CrossPointSettings::COVER_CUSTOM:
      return StrId::STR_COVER_CUSTOM;
    case CrossPointSettings::BLANK:
      return StrId::STR_NONE_OPT;
    case CrossPointSettings::QUICK_RESUME:
      return StrId::STR_QUICK_RESUME;
    case CrossPointSettings::TRANSPARENT_CUSTOM:
      return StrId::STR_TRANSPARENT;
    case CrossPointSettings::BOBO_WALLPAPER:
      return StrId::STR_BOBO_WALLPAPER;
    default:
      return StrId::STR_SLEEP_TODAY;
  }
}

// The sleep-screen setting (设置 › 休眠 edits the same one), with its Quick
// Resume timeout companion following it the way the settings page does.
void setSleepScreen(const uint8_t mode) {
  const bool wasQuick = SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME;
  SETTINGS.sleepScreen = mode;
  if (mode == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME)
    SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT;
  else if (wasQuick)
    SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_NEVER;
  SETTINGS.saveToFile();
}

const char* pushLabel(const poster::Push p) {
  switch (p) {
    case poster::Push::Confirm:
      return tr(STR_POSTER_PUSH_CONFIRM);
    case poster::Push::Off:
      return tr(STR_POSTER_PUSH_OFF);
    default:
      return tr(STR_POSTER_PUSH_AUTO);
  }
}

const char* cleanupLabel(const poster::Cleanup c) {
  switch (c) {
    case poster::Cleanup::Month:
      return tr(STR_POSTER_CLEAN_MONTH);
    case poster::Cleanup::Never:
      return tr(STR_POSTER_CLEAN_NEVER);
    default:
      return tr(STR_POSTER_CLEAN_WEEK);
  }
}

size_t charLen(const char* p) {
  const auto lead = static_cast<uint8_t>(*p);
  size_t len = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
  for (size_t i = 1; i < len; ++i)
    if (!p[i]) return i;
  return len;
}

// Local midnight after `now`, as an epoch.
uint32_t endOfToday(const uint32_t now) {
  const time_t tt = static_cast<time_t>(now);
  std::tm lt{};
  if (!localtime_r(&tt, &lt)) return 0;
  lt.tm_mday += 1;
  lt.tm_hour = lt.tm_min = lt.tm_sec = 0;
  lt.tm_isdst = -1;
  const time_t end = mktime(&lt);
  return end > 0 ? static_cast<uint32_t>(end) : 0;
}

#if BOBO_DISPLAY_INK4
// The full-screen preview on a panel that shows a 16-level page in one refresh (HalDisplay::displayInk4): the
// picture fills the screen (aspect kept and enlarged too - a 480x800 poster on a 684x1216 panel) in the panel's
// own greys - a 2-bit poster's four levels exactly, 4/8/24-bit pictures up to 16 - instead of the dithered 1-bit
// thumbnail. 返回, the info card and a banner stay in the 1-bit frame with no ink under them (holes).
struct PreviewInk {
  HalMemory::PsramBuffer canvas;  // 4 bpp ink, panel layout (GfxRenderer::setInkTarget's)
  size_t bytes = 0;
  bool active = false;  // this render's picture is in the canvas
  Rect holes[3];
  int holeCount = 0;
};
// While a preview is open only (static RAM: one pointer).
PreviewInk* g_previewInk = nullptr;

void releasePreviewInk() {
  delete g_previewInk;
  g_previewInk = nullptr;
}

bool previewInkActive() { return g_previewInk && g_previewInk->active; }

void addInkHole(const Rect& r) {
  if (g_previewInk && g_previewInk->holeCount < 3) g_previewInk->holes[g_previewInk->holeCount++] = r;
}

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
  return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// One ink nibble at logical (x, y): Portrait / PortraitInverted, GfxRendererInternal.h's rotateCoordinates.
inline void putInk(uint8_t* ink, const int stride, const int pw, const int ph, const bool inverted, const int x,
                   const int y, const uint8_t v) {
  const int px = inverted ? pw - 1 - y : y;
  const int py = inverted ? x : ph - 1 - x;
  uint8_t& cell = ink[static_cast<size_t>(py) * stride + (px >> 1)];
  cell = (px & 1) ? static_cast<uint8_t>((cell & 0x0F) | (v << 4)) : static_cast<uint8_t>((cell & 0xF0) | v);
}

// `path` (a BMP, 1/2/4/8/24/32 bpp) into the canvas, fitted to the screen and centred; flip = drawn upside down
// (a landscape poster shown 向左). Rows are read once in file order; nearest source pixel (the posters are made
// at panel sizes, so this is 1:1 or an enlargement).
bool paintPreviewInk(const GfxRenderer& renderer, const char* path, const bool flip) {
  const uint32_t t0 = bobo::time::millis();
  const int pw = renderer.getDisplayWidth();
  const int ph = renderer.getDisplayHeight();
  const int stride = pw / 2;
  const size_t bytes = static_cast<size_t>(stride) * ph;
  if (!g_previewInk) g_previewInk = new (std::nothrow) PreviewInk();
  if (!g_previewInk) return false;
  if (g_previewInk->bytes != bytes) {
    g_previewInk->canvas = HalMemory::allocatePsram(bytes);
    g_previewInk->bytes = g_previewInk->canvas ? bytes : 0;
  }
  uint8_t* ink = g_previewInk->canvas.get();
  if (!ink) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("POSTER", path, file)) return false;
  uint8_t hdr[54];
  if (file.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr)) || hdr[0] != 'B' || hdr[1] != 'M') return false;
  const uint16_t bpp = le16(hdr + 28);
  uint8_t lum[256];
  if (bpp <= 8) {
    // The palette (Bitmap keeps it private): after the DIB header, before parseHeaders() seeks to the pixels.
    uint32_t colors = le32(hdr + 46);
    if (colors == 0 || colors > (1u << bpp)) colors = 1u << bpp;
    for (int i = 0; i < (1 << bpp); ++i) lum[i] = static_cast<uint8_t>(i * 255 / ((1 << bpp) - 1));
    if (!file.seek(14 + le32(hdr + 14))) return false;
    for (uint32_t i = 0; i < colors; ++i) {
      uint8_t q[4];
      if (file.read(q, 4) != 4) return false;
      lum[i] = static_cast<uint8_t>((q[2] * 77 + q[1] * 150 + q[0] * 29) >> 8);
    }
  }
  Bitmap bmp(file);
  if (bmp.parseHeaders() != BmpReaderError::Ok || bmp.getBpp() != bpp) return false;
  const int sw = bmp.getWidth();
  const int sh = bmp.getHeight();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  if (sw <= 0 || sh <= 0 || w <= 0 || h <= 0) return false;
  const float scale = std::min(static_cast<float>(w) / sw, static_cast<float>(h) / sh);
  const int dw = std::clamp(static_cast<int>(sw * scale + 0.5f), 1, w);
  const int dh = std::clamp(static_cast<int>(sh * scale + 0.5f), 1, h);
  const int x0 = (w - dw) / 2;
  const int y0 = (h - dh) / 2;
  const size_t rowBytes = static_cast<size_t>(bmp.getRowBytes());
  auto scratch = HalMemory::allocatePsram(rowBytes + static_cast<size_t>(sw) + static_cast<size_t>(dw) * 2);
  if (!scratch) return false;
  uint8_t* raw = scratch.get();
  uint8_t* inkRow = raw + rowBytes;  // per source pixel
  auto* colMap = reinterpret_cast<uint16_t*>(inkRow + sw + (sw & 1));
  for (int dx = 0; dx < dw; ++dx)
    colMap[dx] = static_cast<uint16_t>(std::min(sw - 1, static_cast<int>((dx + 0.5f) / scale)));
  memset(ink, 0, bytes);
  // Destination rows of source row sy: [rowStart(sy), rowStart(sy + 1)), nearest-pixel sampling.
  auto rowStart = [&](const int sy) { return std::clamp(static_cast<int>(sy * scale + 0.5f), 0, dh); };
  for (int i = 0; i < sh; ++i) {
    if (file.read(raw, rowBytes) != static_cast<int>(rowBytes)) {
      LOG_ERR("POSTER", "short BMP: %s (row %d)", path, i);
      break;
    }
    const int sy = bmp.isTopDown() ? i : sh - 1 - i;
    const int dyEnd = rowStart(sy + 1);
    int dy = rowStart(sy);
    if (dy >= dyEnd) continue;
    for (int sx = 0; sx < sw; ++sx) {
      uint8_t l;
      switch (bpp) {
        case 1:
        case 2:
        case 4:
        case 8: {
          const int bit = sx * bpp;
          const int idx = (raw[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1);
          l = lum[idx];
          break;
        }
        case 24:
          l = static_cast<uint8_t>((raw[sx * 3 + 2] * 77 + raw[sx * 3 + 1] * 150 + raw[sx * 3] * 29) >> 8);
          break;
        default:  // 32
          l = static_cast<uint8_t>((raw[sx * 4 + 2] * 77 + raw[sx * 4 + 1] * 150 + raw[sx * 4] * 29) >> 8);
          break;
      }
      inkRow[sx] = static_cast<uint8_t>(((255 - l) * 15 + 127) / 255);
    }
    for (; dy < dyEnd; ++dy)
      for (int dx = 0; dx < dw; ++dx)
        if (const uint8_t v = inkRow[colMap[dx]]) putInk(ink, stride, pw, ph, flip, x0 + dx, y0 + dy, v);
  }
  LOG_INF("POSTER", "full-screen preview: %s %dx%d %u bpp -> %dx%d at (%d,%d)%s, %lu ms", path, sw, sh,
          static_cast<unsigned>(bpp), dw, dh, x0, y0, flip ? " turned" : "",
          static_cast<unsigned long>(bobo::time::millis() - t0));
  return true;
}

// Paper under the chrome: the holes (logical, Portrait) lose their ink.
void clearInkHoles(const GfxRenderer& renderer) {
  uint8_t* ink = g_previewInk ? g_previewInk->canvas.get() : nullptr;
  if (!ink) return;
  const int pw = renderer.getDisplayWidth();
  const int ph = renderer.getDisplayHeight();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  for (int k = 0; k < g_previewInk->holeCount; ++k) {
    const Rect& r = g_previewInk->holes[k];
    for (int y = std::max(0, r.y); y < std::min(h, r.y + r.height); ++y)
      for (int x = std::max(0, r.x); x < std::min(w, r.x + r.width); ++x) putInk(ink, pw / 2, pw, ph, false, x, y, 0);
  }
}
#endif

}  // namespace

HuabaoActivity::HuabaoActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : Activity("Huabao", renderer, mappedInput) {}

HuabaoActivity::~HuabaoActivity() = default;

void HuabaoActivity::onEnter() {
  Activity::onEnter();
  targets_.reserve(48);
  cells_.reserve(16);
  thumbs_.reserve(kMaxThumbs);
  popup_ = makeUniqueNoThrow<OptionPopup>();
  // Folders may have been dropped in (USB drive, file transfer) since boot;
  // expired ones past the retention go before the library shows.
  poster::reload();
  poster::cleanup(false);
  seenSyncGen_ = poster::sync::generation();
  refresh();
  requestUpdate();
}

void HuabaoActivity::onExit() {
  if (popup_) popup_->dismiss();
  popup_.reset();
  targets_.clear();
  targets_.shrink_to_fit();
  cells_.clear();
  cells_.shrink_to_fit();
  items_.clear();
  items_.shrink_to_fit();
  thumbs_.clear();
  thumbs_.shrink_to_fit();
#if BOBO_DISPLAY_INK4
  releasePreviewInk();
#endif
  Activity::onExit();
}

// --- data -----------------------------------------------------------------------

void HuabaoActivity::refresh() {
  hasChoice_ = poster::choose(choice_);
  nextCount_ = poster::upcoming(next_, 3);
  settings_ = poster::settings();
  stats_ = poster::stats();
  newCount_ = poster::newCount();
  pendingCount_ = poster::pendingCount();
  poster::list(filter_, items_);
  layoutGrid();
  seenStoreGen_ = poster::generation();
}

// Cells in reading order; a landscape poster takes two columns and moves to
// the next row when only one is left.
void HuabaoActivity::layoutGrid() {
  cells_.clear();
  const int rows = gridRows();
  int page = 0, row = 0, col = 0;
  auto nextRow = [&] {
    col = 0;
    if (++row >= rows) {
      row = 0;
      ++page;
    }
  };
  for (int i = 0; i < static_cast<int>(items_.size()); ++i) {
    const bool wide = items_[i].landscape;
    const int span = wide ? 2 : 1;
    if (col + span > kGridCols) nextRow();
    Cell cell;
    cell.item = i;
    cell.page = page;
    cell.row = row;
    cell.col = col;
    cell.wide = wide;
    cells_.push_back(cell);
    col += span;
    if (col >= kGridCols) nextRow();
  }
  pages_ = cells_.empty() ? 1 : cells_.back().page + 1;
  page_ = std::clamp(page_, 0, pages_ - 1);
}

const poster::Thumb* HuabaoActivity::thumbFor(const char* path, const int maxW, const int maxH, const bool upright) {
  char key[200];
  snprintf(key, sizeof(key), "%s@%dx%d%c", path, maxW, maxH, upright ? 'u' : 'p');
  for (auto& c : thumbs_)
    if (c.key == key) return c.failed ? nullptr : &c.thumb;
  if (static_cast<int>(thumbs_.size()) >= kMaxThumbs) thumbs_.erase(thumbs_.begin());
  thumbs_.emplace_back();
  CachedThumb& c = thumbs_.back();
  c.key = key;
  c.failed = !poster::makeThumb(path, maxW, maxH, upright, c.thumb);
  return c.failed ? nullptr : &c.thumb;
}

void HuabaoActivity::setBanner(const char* text) {
  banner_ = text ? text : "";
  bannerUntil_ = bobo::time::millis() + kBannerMs;
  requestUpdate();
}

void HuabaoActivity::onSyncDone() {
  // A pull may have replaced files under the same names.
  thumbs_.clear();
  refresh();
  if (!syncByUser_) return;
  syncByUser_ = false;
  char text[96];
  switch (poster::sync::state()) {
    case poster::sync::State::Ok:
      if (poster::sync::lastAdded() > 0)
        snprintf(text, sizeof(text), tr(STR_POSTER_SYNC_NEW_FMT), poster::sync::lastAdded());
      else
        snprintf(text, sizeof(text), "%s", tr(STR_POSTER_SYNC_DONE));
      break;
    case poster::sync::State::Offline:
      snprintf(text, sizeof(text), "%s", tr(STR_POSTER_SYNC_OFFLINE));
      break;
    case poster::sync::State::NotBound:
      snprintf(text, sizeof(text), "%s", tr(STR_POSTER_NOT_BOUND));
      break;
    default:
      snprintf(text, sizeof(text), "%s", tr(STR_POSTER_SYNC_FAILED));
      break;
  }
  setBanner(text);
}

// --- input ----------------------------------------------------------------------

void HuabaoActivity::loop() {
  if (!banner_.empty() && static_cast<int32_t>(bobo::time::millis() - bannerUntil_) >= 0) {
    banner_.clear();
    requestUpdate();
  }
  if (const uint32_t gen = poster::sync::generation(); gen != seenSyncGen_) {
    seenSyncGen_ = gen;
    if (!poster::sync::busy()) onSyncDone();
    requestUpdate();
  }
  if (poster::generation() != seenStoreGen_) {
    refresh();
    requestUpdate();
  }
  if (popup_ && popup_->isActive()) {
    popup_->handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  if (pending_ != Pending::None) {
    runPending();
    return;
  }

  using Button = MappedInputManager::Button;
  using Swipe = MappedInputManager::SwipeDir;
  if (mappedInput.wasReleased(Button::Back) || mappedInput.wasBackGesture()) {
    back();
    return;
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    // Later targets sit on top.
    for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
      if (!contains(it->rect, x, y)) continue;
      haptic_feedback::touchAction();
      const Target target = *it;
      act(target);
      break;
    }
    return;
  }
  const Swipe swipe = mappedInput.wasSwipe();
  if (!previewing_ && tab_ == Tab::Library && pages_ > 1 && (swipe == Swipe::Left || swipe == Swipe::Right)) {
    page_ = (page_ + (swipe == Swipe::Left ? 1 : -1) + pages_) % pages_;
    selected_ = 0;
    requestUpdate();
    return;
  }
  const bool prev = mappedInput.wasReleased(Button::Up) || mappedInput.wasReleased(Button::Left);
  const bool next = !prev && (mappedInput.wasReleased(Button::Down) || mappedInput.wasReleased(Button::Right));
  if (prev || next) {
    step(prev ? -1 : 1);
  } else if (mappedInput.wasReleased(Button::Confirm) && !targets_.empty()) {
    const Target target = targets_[std::clamp(selected_, 0, static_cast<int>(targets_.size()) - 1)];
    act(target);
  }
}

void HuabaoActivity::back() {
  if (previewing_) {
    closePreview();
    requestUpdate();
    return;
  }
  finish();
}

// Button boards: the cursor walks the targets; in the library it turns the page at the ends.
void HuabaoActivity::step(const int dir) {
  const int count = static_cast<int>(targets_.size());
  if (count == 0) return;
  const int next = selected_ + dir;
  if (!previewing_ && tab_ == Tab::Library && pages_ > 1 && (next < 0 || next >= count)) {
    page_ = (page_ + dir + pages_) % pages_;
    selected_ = dir > 0 ? 0 : INT32_MAX;  // clamped to the last target by the next render
  } else {
    selected_ = (next + count) % count;
  }
  requestUpdate();
}

void HuabaoActivity::openPreview(const poster::Item& item, const bool fromCurrent) {
  preview_ = item;
  previewFavorite_ = item.favorite;
  previewing_ = true;
  previewInfo_ = true;
  previewFromCurrent_ = fromCurrent;
  needHalf_ = true;
  selected_ = 0;
  if (item.ref.kind == poster::Ref::Kind::Poster && item.isNew) poster::markSeen(item.ref.value);
  requestUpdate();
}

void HuabaoActivity::closePreview() {
#if BOBO_DISPLAY_INK4
  releasePreviewInk();
#endif
  previewing_ = false;
  needHalf_ = true;
  selected_ = 0;
  refresh();
}

void HuabaoActivity::askDuration(const poster::Ref& ref, const bool forLock, const uint32_t ownEnd) {
  if (!popup_ || ref.empty()) return;
  durationForLock_ = forLock;
  durationRef_ = ref;
  durationOwnEnd_ = ownEnd;
  const uint32_t now = poster::now();
  const char* labels[5];
  durationCount_ = 0;
  auto add = [&](const Duration d, const StrId label) {
    durations_[durationCount_] = d;
    labels[durationCount_++] = I18N.get(label);
  };
  add(Duration::Forever, StrId::STR_POSTER_DUR_FOREVER);
  // Ends in clock time need the clock.
  if (now) {
    add(Duration::Today, StrId::STR_POSTER_DUR_TODAY);
    add(Duration::Until, StrId::STR_POSTER_DUR_UNTIL);
    add(Duration::Hours, StrId::STR_POSTER_DUR_HOURS);
  }
  if (ref.kind == poster::Ref::Kind::Poster && ownEnd && ownEnd != poster::kForever && (!now || ownEnd > now))
    add(Duration::Follow, StrId::STR_POSTER_DUR_FOLLOW);
  popup_->show(forLock ? tr(STR_POSTER_LOCK_DURATION) : tr(STR_POSTER_DURATION), labels, durationCount_, 0,
               [this](const int i) { runDuration(i); });
  requestUpdate();
}

// Runs inside the popup's callback: a follow-up popup waits for the next loop pass.
void HuabaoActivity::runDuration(const int index) {
  if (index < 0 || index >= durationCount_) return;
  switch (durations_[index]) {
    case Duration::Forever:
      applyUntil(poster::kForever);
      break;
    case Duration::Today:
      applyUntil(endOfToday(poster::now()));
      break;
    case Duration::Until:
      pending_ = Pending::Hours;
      break;
    case Duration::Hours:
      pending_ = Pending::NHours;
      break;
    case Duration::Follow:
      // A poster applied with 0 follows its own end; a lock needs the time itself.
      applyUntil(durationForLock_ ? durationOwnEnd_ : 0);
      break;
  }
}

void HuabaoActivity::applyUntil(const uint32_t until) {
  const bool ok = durationForLock_ ? poster::lock(durationRef_, until) : poster::apply(durationRef_, until);
  if (ok && previewing_) {
    closePreview();
    tab_ = Tab::Current;
  }
  refresh();
  setBanner(!ok ? tr(STR_POSTER_BROKEN) : durationForLock_ ? tr(STR_POSTER_DONE_LOCKED) : tr(STR_POSTER_DONE_SET));
}

void HuabaoActivity::runPending() {
  const Pending what = pending_;
  pending_ = Pending::None;
  if (!popup_) return;
  if (what == Pending::Hours) {
    const uint32_t now = poster::now();
    if (!now) return;
    std::vector<std::string> labels;
    labels.reserve(kHourChoices);
    hourCount_ = 0;
    // The next full hours.
    uint32_t t = (now / 3600 + 1) * 3600;
    for (int i = 0; i < kHourChoices; ++i, t += 3600) {
      char text[32];
      hourChoices_[i] = t;
      formatWhen(t, text, sizeof(text));
      labels.emplace_back(text);
      ++hourCount_;
    }
    popup_->show(StrId::STR_POSTER_PICK_UNTIL, labels, 0, [this](const int i) {
      if (i >= 0 && i < hourCount_) applyUntil(hourChoices_[i]);
    });
  } else if (what == Pending::NHours) {
    std::vector<std::string> labels;
    labels.reserve(kNHourCount);
    for (int i = 0; i < kNHourCount; ++i) {
      char text[24];
      snprintf(text, sizeof(text), tr(STR_POSTER_HOURS_FMT), kNHours[i]);
      labels.emplace_back(text);
    }
    popup_->show(StrId::STR_POSTER_DURATION, labels, 0, [this](const int i) {
      const uint32_t now = poster::now();
      if (i >= 0 && i < kNHourCount && now) applyUntil(now + static_cast<uint32_t>(kNHours[i]) * 3600);
    });
  } else if (what == Pending::DeleteAsk) {
    const char* options[] = {tr(STR_CANCEL), tr(STR_POSTER_DELETE)};
    const bool image = preview_.ref.kind == poster::Ref::Kind::Image;
    popup_->showMessage(preview_.title, image ? tr(STR_POSTER_DELETE_IMAGE_ASK) : tr(STR_POSTER_DELETE_ASK), options,
                        2, 0, [this](const int i) {
                          if (i != 1) return;
                          const bool ok = poster::remove(preview_.ref);
                          thumbs_.clear();
                          if (previewing_) closePreview();
                          setBanner(ok ? tr(STR_POSTER_DONE_DELETED) : tr(STR_POSTER_BROKEN));
                        });
  }
  requestUpdate();
}

void HuabaoActivity::showSource() {
  if (!popup_) return;
  std::string msg;
  char line[160];
  char a[40], b[40];
  if (preview_.ref.kind == poster::Ref::Kind::Image) {
    snprintf(line, sizeof(line), tr(STR_POSTER_INFO_SOURCE_FMT), tr(STR_POSTER_FILTER_IMAGES));
    msg += line;
  } else {
    const bool known = poster::find(preview_.ref.value, entry_);
    snprintf(line, sizeof(line), tr(STR_POSTER_INFO_SOURCE_FMT),
             known && entry_.source[0] ? entry_.source : tr(STR_POSTER_SOURCE_LOCAL));
    msg += line;
    if (known && entry_.receivedAt) {
      formatWhen(entry_.receivedAt, a, sizeof(a));
      snprintf(line, sizeof(line), tr(STR_POSTER_INFO_RECEIVED_FMT), a);
      msg += "\n";
      msg += line;
    }
    if (known) {
      a[0] = b[0] = '\0';
      formatWhen(entry_.from, a, sizeof(a));
      formatWhen(entry_.until, b, sizeof(b));
      snprintf(line, sizeof(line), tr(STR_POSTER_INFO_WINDOW_FMT), a[0] ? a : tr(STR_POSTER_INFO_ANY),
               b[0] ? b : tr(STR_POSTER_INFO_ANY));
      msg += "\n";
      msg += line;
      if (entry_.landscape) {
        msg += "\n";
        msg += tr(STR_POSTER_LANDSCAPE);
      }
    }
  }
  if (preview_.path[0]) {
    snprintf(line, sizeof(line), tr(STR_POSTER_INFO_FILE_FMT), preview_.path);
    msg += "\n";
    msg += line;
  }
  const char* options[] = {tr(STR_BACK)};
  popup_->showMessage(tr(STR_POSTER_SOURCE), msg.c_str(), options, 1, 0, [](int) {});
  requestUpdate();
}

void HuabaoActivity::openSetting(const int row) {
  switch (row) {
    case 0: {
      if (!popup_) return;
      const char* labels[CrossPointSettings::SLEEP_SCREEN_MODE_COUNT];
      for (int i = 0; i < CrossPointSettings::SLEEP_SCREEN_MODE_COUNT; ++i)
        labels[i] = I18N.get(sleepModeLabel(static_cast<uint8_t>(i)));
      popup_->show(tr(STR_POSTER_SET_DEFAULT), labels, CrossPointSettings::SLEEP_SCREEN_MODE_COUNT, SETTINGS.sleepScreen,
                   [this](const int i) {
                     if (i >= 0 && i < CrossPointSettings::SLEEP_SCREEN_MODE_COUNT) setSleepScreen(static_cast<uint8_t>(i));
                     refresh();
                   });
      break;
    }
    case 1: {
      if (!popup_) return;
      const char* labels[] = {tr(STR_POSTER_PUSH_AUTO), tr(STR_POSTER_PUSH_CONFIRM), tr(STR_POSTER_PUSH_OFF)};
      popup_->show(tr(STR_POSTER_SET_PUSH), labels, 3, static_cast<int>(settings_.push), [this](const int i) {
        if (i < 0 || i > 2) return;
        settings_.push = static_cast<poster::Push>(i);
        poster::setSettings(settings_);
        refresh();
      });
      break;
    }
    case 2:
      settings_.lockBeatsApps = !settings_.lockBeatsApps;
      poster::setSettings(settings_);
      break;
    case 3:
      settings_.rotateLeft = !settings_.rotateLeft;
      poster::setSettings(settings_);
      break;
    case 4:
      settings_.badge = !settings_.badge;
      poster::setSettings(settings_);
      break;
    case 5: {
      if (!popup_) return;
      const char* labels[] = {tr(STR_POSTER_CLEAN_WEEK), tr(STR_POSTER_CLEAN_MONTH), tr(STR_POSTER_CLEAN_NEVER)};
      popup_->show(tr(STR_POSTER_SET_CLEANUP), labels, 3, static_cast<int>(settings_.cleanup), [this](const int i) {
        if (i < 0 || i > 2) return;
        settings_.cleanup = static_cast<poster::Cleanup>(i);
        poster::setSettings(settings_);
        refresh();
      });
      break;
    }
    default:
      return;
  }
  refresh();
  requestUpdate();
}

void HuabaoActivity::act(const Target& target) {
  switch (target.action) {
    case Action::Tab:
      tab_ = static_cast<Tab>(std::clamp(target.index, 0, 2));
      selected_ = 0;
      break;
    case Action::Lock:
      if (!hasChoice_) {
        setBanner(tr(STR_POSTER_NOTHING));
        return;
      }
      askDuration(choice_.ref, true, choice_.until);
      return;
    case Action::Unlock:
      poster::unlock();
      refresh();
      setBanner(tr(STR_POSTER_DONE_UNLOCKED));
      return;
    case Action::Change:
      tab_ = Tab::Library;
      selected_ = 0;
      break;
    case Action::End:
      if (!hasChoice_ || !poster::endCurrent()) {
        setBanner(tr(STR_POSTER_NOTHING));
        return;
      }
      refresh();
      setBanner(tr(STR_POSTER_DONE_ENDED));
      return;
    case Action::Preview: {
      if (!hasChoice_) {
        setBanner(tr(STR_POSTER_PREVIEW_DEFAULT));
        return;
      }
      // Built in place: an Item is too large for a temporary on the loop stack.
      poster::Item& item = preview_;
      item.~Item();
      new (&item) poster::Item();
      item.ref = choice_.ref;
      memcpy(item.path, choice_.path, sizeof(item.path));
      memcpy(item.title, choice_.title, sizeof(item.title));
      memcpy(item.source, choice_.source, sizeof(item.source));
      item.landscape = choice_.landscape;
      item.locked = choice_.locked;
      item.current = true;
      item.until = choice_.until == poster::kForever ? 0 : choice_.until;
      if (choice_.ref.kind == poster::Ref::Kind::Poster && poster::find(choice_.ref.value, entry_)) {
        item.favorite = entry_.favorite;
        item.from = entry_.from;
        item.receivedAt = entry_.receivedAt;
      }
      openPreview(item, true);
      return;
    }
    case Action::Sync:
      if (poster::sync::busy()) return;
      if (poster::sync::start(true))
        syncByUser_ = true;
      else
        setBanner(tr(STR_POSTER_SYNC_FAILED));
      break;
    case Action::Filter:
      filter_ = static_cast<poster::Filter>(std::clamp(target.index, 0, 3));
      page_ = 0;
      selected_ = 0;
      refresh();
      break;
    case Action::Item:
      if (target.index >= 0 && target.index < static_cast<int>(cells_.size()))
        openPreview(items_[cells_[target.index].item], false);
      return;
    case Action::SetLock:
      askDuration(preview_.ref, false, preview_.until);
      return;
    case Action::Favorite:
      previewFavorite_ = !previewFavorite_;
      poster::setFavorite(preview_.ref.value, previewFavorite_);
      break;
    case Action::Delete:
      pending_ = Pending::DeleteAsk;
      return;
    case Action::Source:
      showSource();
      return;
    case Action::Apply: {
      const bool ok = poster::apply(preview_.ref, 0);
      closePreview();
      tab_ = Tab::Current;
      setBanner(ok ? tr(STR_POSTER_DONE_SET) : tr(STR_POSTER_BROKEN));
      return;
    }
    case Action::Ignore: {
      const bool ok = poster::remove(preview_.ref);
      thumbs_.clear();
      closePreview();
      setBanner(ok ? tr(STR_POSTER_DONE_IGNORED) : tr(STR_POSTER_BROKEN));
      return;
    }
    case Action::Close:
      closePreview();
      break;
    case Action::ToggleInfo:
      previewInfo_ = !previewInfo_;
      break;
    case Action::Setting:
      openSetting(target.index);
      return;
    case Action::ClearExpired: {
      char text[48];
      snprintf(text, sizeof(text), tr(STR_POSTER_CLEARED_FMT), poster::cleanup(true));
      thumbs_.clear();
      refresh();
      setBanner(text);
      return;
    }
    case Action::None:
      return;
  }
  requestUpdate();
}

// --- drawing --------------------------------------------------------------------

void HuabaoActivity::addTarget(const Rect& rect, const Action action, const int index) {
  Target t;
  t.rect = rect;
  t.action = action;
  t.index = index;
  targets_.push_back(t);
}

int HuabaoActivity::contentTop() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return m.topPadding + m.headerHeight;
}

int HuabaoActivity::contentBottom() const {
  const auto& m = UITheme::getInstance().getMetrics();
  return renderer.getScreenHeight() - (mappedInput.hasTouch() ? kGap * 2 : m.buttonHintsHeight + kGap);
}

int HuabaoActivity::gridRows() const {
  const int top = contentTop() + kGap + kSegH + kSection + kChipH + kGap + lineH(renderer, SMALL_FONT_ID) + kGap;
  const int bottom = contentBottom() - chrome::kDot * 3 - kGap;
  return bottom - top >= kTwoRowsMinH ? 2 : 1;
}

void HuabaoActivity::formatWhen(const uint32_t t, char* out, const size_t cap) const {
  if (!cap) return;
  out[0] = '\0';
  if (!t || t == poster::kForever) return;
  const time_t tt = static_cast<time_t>(t);
  std::tm lt{};
  if (!localtime_r(&tt, &lt)) return;
  if (const uint32_t now = poster::now()) {
    const time_t nt = static_cast<time_t>(now);
    const time_t tomorrow = nt + 86400;
    std::tm today{}, next{};
    if (localtime_r(&nt, &today) && today.tm_year == lt.tm_year && today.tm_yday == lt.tm_yday) {
      snprintf(out, cap, tr(STR_POSTER_TODAY_FMT), lt.tm_hour, lt.tm_min);
      return;
    }
    if (localtime_r(&tomorrow, &next) && next.tm_year == lt.tm_year && next.tm_yday == lt.tm_yday) {
      snprintf(out, cap, tr(STR_POSTER_TOMORROW_FMT), lt.tm_hour, lt.tm_min);
      return;
    }
  }
  snprintf(out, cap, tr(STR_POSTER_DATE_FMT), lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min);
}

int HuabaoActivity::pillRow(const int y, const char* const* labels, const bool* solid, const Action* actions,
                            const int count) {
  const int w = renderer.getScreenWidth();
  const int avail = w - UITheme::getInstance().getMetrics().contentSidePadding * 2;
  int widths[5] = {};
  auto measure = [&](const int font) {
    int total = 0;
    for (int i = 0; i < count; ++i) {
      widths[i] = std::max(chrome::kTouch * 3 / 2, chrome::pillWidth(renderer, font, labels[i]));
      total += widths[i] + (i ? kPillGap : 0);
    }
    return total;
  };
  int font = UI_10_FONT_ID;
  int total = measure(font);
  if (total > avail) {
    font = SMALL_FONT_ID;
    total = measure(font);
  }
  if (total > avail) {
    const int each = (avail - kPillGap * (count - 1)) / count;
    for (int i = 0; i < count; ++i) widths[i] = each;
    total = avail;
  }
  int x = (w - total) / 2;
  for (int i = 0; i < count; ++i) {
    const Rect pill{x, y, widths[i], kPillH};
    chrome::pill(renderer, pill, font, labels[i], solid[i]);
    addTarget(Rect{pill.x - kPillGap / 2, pill.y - kGap / 2, pill.width + kPillGap, pill.height + kGap}, actions[i]);
    x += widths[i] + kPillGap;
  }
  return y + kPillH;
}

// Greedy wrap into at most maxLines; the last line ends in an ellipsis when
// text is left. Returns the height used.
int HuabaoActivity::drawWrapped(const int fontId, const int x, const int y, const int maxW, const char* text,
                                const int maxLines, const bool center) {
  const int lh = lineH(renderer, fontId);
  const bool spaces = !I18N.isChinese();
  int lines = 0;
  const char* p = text;
  std::string candidate;
  std::string line;
  while (p && *p && lines < maxLines) {
    size_t used = 0, lastSpace = 0;
    while (p[used]) {
      const size_t len = charLen(p + used);
      candidate.assign(p, used + len);
      if (renderer.getTextWidth(fontId, candidate.c_str()) > maxW) break;
      if (p[used] == ' ') lastSpace = used;
      used += len;
    }
    if (used == 0)
      used = charLen(p);
    else if (p[used] && spaces && lastSpace > 0)
      used = lastSpace;
    if (lines == maxLines - 1 && p[used])
      line = renderer.truncatedText(fontId, p, maxW);
    else
      line.assign(p, used);
    const int lx = center ? x + (maxW - renderer.getTextWidth(fontId, line.c_str())) / 2 : x;
    renderer.drawText(fontId, lx, y + lines * lh, line.c_str());
    ++lines;
    p += used;
    while (*p == ' ') ++p;
  }
  return lines * lh;
}

void HuabaoActivity::drawMark(const int x, const int y, const char* text) {
  const int h = lineH(renderer, SMALL_FONT_ID) + 2;
  const int mw = renderer.getTextWidth(SMALL_FONT_ID, text) + kMarkPadX * 2;
  chrome::pill(renderer, Rect{x, y, mw, h}, SMALL_FONT_ID, text, true);
}

void HuabaoActivity::drawTabs(const int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const char* labels[] = {tr(STR_POSTER_TAB_CURRENT), tr(STR_POSTER_TAB_LIBRARY), tr(STR_POSTER_TAB_SETTINGS)};
  const Rect bar{side, y, w - side * 2, kSegH};
  chrome::segmented(renderer, bar, labels, 3, static_cast<int>(tab_), UI_10_FONT_ID);
  for (int i = 0; i < 3; ++i) addTarget(chrome::segmentRect(bar, 3, i), Action::Tab, i);
}

void HuabaoActivity::drawCurrent(int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int contentW = w - side * 2;
  const int bottom = contentBottom();
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  const int nextRows = std::max(1, nextCount_);
  const int below = kGap + bodyH + smallH + kSection + kPillH * 2 + kGap + kSection + smallH + kGap +
                    nextRows * (smallH + kGap / 2) + kSection + smallH * 2;
  const int thumbH = std::clamp(bottom - y - below, kMinThumbH, kMaxThumbH);

  // What sleep would show now: the poster (a landscape one the right way up),
  // or a card naming the default.
  if (hasChoice_) {
    const poster::Thumb* t = choice_.path[0] ? thumbFor(choice_.path, contentW, thumbH, choice_.landscape) : nullptr;
    if (t) {
      const int tx = (w - t->w) / 2;
      const int ty = y + (thumbH - t->h) / 2;
      poster::drawThumb(renderer, *t, tx, ty);
      renderer.drawRect(tx - 1, ty - 1, t->w + 2, t->h + 2, true);
    } else {
      const Rect box{side, y, contentW, thumbH};
      chrome::card(renderer, box, true);
      drawWrapped(SMALL_FONT_ID, side, y + thumbH / 2 - smallH / 2, contentW, tr(STR_POSTER_BROKEN), 1, true);
    }
  } else {
    const int cardH = std::min(thumbH, kDefaultCardH);
    const Rect card{side, y + (thumbH - cardH) / 2, contentW, cardH};
    chrome::card(renderer, card, true);
    const char* caption = tr(STR_POSTER_SET_DEFAULT);
    const char* mode = I18N.get(sleepModeLabel(SETTINGS.sleepScreen));
    const int titleH = lineH(renderer, UI_12_FONT_ID);
    const int top = card.y + (cardH - smallH - kGap - titleH) / 2;
    renderer.drawText(SMALL_FONT_ID, (w - renderer.getTextWidth(SMALL_FONT_ID, caption)) / 2, top, caption);
    const int mw = renderer.getTextWidth(UI_12_FONT_ID, mode, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, (w - mw) / 2, top + smallH + kGap, mode, true, EpdFontFamily::BOLD);
  }
  y += thumbH + kGap;

  // Its title and why it shows.
  char status[200];
  char when[48];
  if (hasChoice_) {
    const auto title = renderer.truncatedText(UI_10_FONT_ID, choice_.title, contentW);
    renderer.drawText(UI_10_FONT_ID, (w - renderer.getTextWidth(UI_10_FONT_ID, title.c_str())) / 2, y,
                      title.c_str());
    formatWhen(choice_.until, when, sizeof(when));
    char until[64] = {};
    if (when[0]) snprintf(until, sizeof(until), tr(STR_POSTER_UNTIL_FMT), when);
    const char* source = choice_.ref.kind == poster::Ref::Kind::Image ? tr(STR_POSTER_FILTER_IMAGES)
                         : choice_.source[0]                          ? choice_.source
                                                                      : tr(STR_POSTER_SOURCE_LOCAL);
    if (choice_.locked)
      snprintf(status, sizeof(status), "%s%s%s", tr(STR_POSTER_LOCKED), until[0] ? " · " : "", until);
    else
      snprintf(status, sizeof(status), "%s · %s", source, until[0] ? until : tr(STR_POSTER_NO_END));
  } else {
    renderer.drawText(UI_10_FONT_ID, (w - renderer.getTextWidth(UI_10_FONT_ID, tr(STR_POSTER_DEFAULT_HINT))) / 2, y,
                      tr(STR_POSTER_DEFAULT_HINT));
    snprintf(status, sizeof(status), tr(STR_POSTER_DEFAULT_FMT), I18N.get(sleepModeLabel(SETTINGS.sleepScreen)));
  }
  y += bodyH;
  const auto statusText = renderer.truncatedText(SMALL_FONT_ID, status, contentW);
  renderer.drawText(SMALL_FONT_ID, (w - renderer.getTextWidth(SMALL_FONT_ID, statusText.c_str())) / 2, y,
                    statusText.c_str());
  y += smallH + kSection;

  // 锁定|解锁 换一张 结束这张 / 全屏预览 立即同步
  {
    const bool locked = hasChoice_ && choice_.locked;
    const char* labels[] = {locked ? tr(STR_POSTER_UNLOCK) : tr(STR_POSTER_LOCK), tr(STR_POSTER_CHANGE),
                            tr(STR_POSTER_END)};
    const bool solid[] = {locked, false, false};
    const Action actions[] = {locked ? Action::Unlock : Action::Lock, Action::Change, Action::End};
    y = pillRow(y, labels, solid, actions, 3) + kGap;
  }
  {
    const char* labels[] = {tr(STR_POSTER_PREVIEW),
                            poster::sync::busy() ? tr(STR_POSTER_SYNCING) : tr(STR_POSTER_SYNC_NOW)};
    const bool solid[] = {false, false};
    const Action actions[] = {Action::Preview, Action::Sync};
    y = pillRow(y, labels, solid, actions, 2) + kSection;
  }

  // 接下来: the scheduled ones by start.
  chrome::sectionLabel(renderer, side, y, tr(STR_POSTER_NEXT));
  y += smallH + kGap;
  if (nextCount_ == 0) {
    renderer.drawText(SMALL_FONT_ID, side, y, tr(STR_POSTER_NEXT_NONE));
    y += smallH + kGap / 2;
  }
  for (int i = 0; i < nextCount_; ++i) {
    formatWhen(next_[i].at, when, sizeof(when));
    char line[200];
    snprintf(line, sizeof(line), tr(STR_POSTER_NEXT_FMT), when, next_[i].title);
    renderer.drawText(SMALL_FONT_ID, side, y, renderer.truncatedText(SMALL_FONT_ID, line, contentW).c_str());
    y += smallH + kGap / 2;
  }

  // The rule, at the foot.
  const int ruleY = std::max(y + kSection, bottom - smallH * 2);
  drawWrapped(SMALL_FONT_ID, side, ruleY, contentW, tr(STR_POSTER_RULE), 2, true);
}

void HuabaoActivity::drawLibrary(int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int contentW = w - side * 2;
  const int smallH = lineH(renderer, SMALL_FONT_ID);

  // 推送(新) 收藏 最近 我的图片
  char pushText[48];
  if (newCount_ > 0)
    snprintf(pushText, sizeof(pushText), tr(STR_POSTER_FILTER_PUSH_NEW_FMT), newCount_);
  else
    snprintf(pushText, sizeof(pushText), "%s", tr(STR_POSTER_FILTER_PUSH));
  const char* labels[] = {pushText, tr(STR_POSTER_FILTER_FAV), tr(STR_POSTER_FILTER_RECENT),
                          tr(STR_POSTER_FILTER_IMAGES)};
  int x = side;
  for (int i = 0; i < 4; ++i) {
    const int cw = chrome::chipWidth(renderer, SMALL_FONT_ID, labels[i]);
    const Rect chip{x, y, cw, kChipH};
    chrome::chip(renderer, chip, SMALL_FONT_ID, labels[i], static_cast<int>(filter_) == i);
    addTarget(chip, Action::Filter, i);
    x += cw + kGap;
  }
  y += kChipH + kGap;
  if (filter_ == poster::Filter::Push && pendingCount_ > 0) {
    char text[64];
    snprintf(text, sizeof(text), tr(STR_POSTER_PENDING_FMT), pendingCount_);
    renderer.drawText(SMALL_FONT_ID, side, y, text);
  }
  y += smallH + kGap;

  const int gridTop = y;
  const int dotsH = chrome::kDot * 3;
  const int gridBottom = contentBottom() - dotsH - kGap;
  if (items_.empty()) {
    const StrId empty = filter_ == poster::Filter::Push        ? StrId::STR_POSTER_EMPTY_PUSH
                        : filter_ == poster::Filter::Favorites ? StrId::STR_POSTER_EMPTY_FAV
                        : filter_ == poster::Filter::Recent    ? StrId::STR_POSTER_EMPTY_RECENT
                                                               : StrId::STR_POSTER_EMPTY_IMAGES;
    drawWrapped(UI_10_FONT_ID, side, gridTop + (gridBottom - gridTop) / 3, contentW, I18N.get(empty), 4, true);
    return;
  }
  const int rows = gridRows();
  const int cellW = (contentW - kGap * (kGridCols - 1)) / kGridCols;
  const int captionH = smallH + kGap / 2;
  const int cellH = (gridBottom - gridTop - kGap * (rows - 1)) / rows;
  const int thumbH = cellH - captionH;
  for (int c = 0; c < static_cast<int>(cells_.size()); ++c) {
    const Cell& cell = cells_[c];
    if (cell.page != page_) continue;
    const poster::Item& it = items_[cell.item];
    const int spanW = cell.wide ? cellW * 2 + kGap : cellW;
    const int cx = side + cell.col * (cellW + kGap);
    const int cy = gridTop + cell.row * (cellH + kGap);
    const poster::Thumb* t = it.path[0] ? thumbFor(it.path, spanW, thumbH, it.landscape) : nullptr;
    int tx = cx, ty = cy, tw = spanW, th = thumbH;
    if (t) {
      tw = t->w;
      th = t->h;
      tx = cx + (spanW - tw) / 2;
      ty = cy + (thumbH - th) / 2;
      poster::drawThumb(renderer, *t, tx, ty);
    }
    renderer.drawRect(tx - 1, ty - 1, tw + 2, th + 2, true);
    if (!t) {
      const auto text = renderer.truncatedText(SMALL_FONT_ID, tr(STR_POSTER_BROKEN), tw - kGap);
      renderer.drawText(SMALL_FONT_ID, tx + (tw - renderer.getTextWidth(SMALL_FONT_ID, text.c_str())) / 2,
                        ty + th / 2 - smallH / 2, text.c_str());
    }
    const char* mark = it.pending  ? tr(STR_POSTER_MARK_PENDING)
                       : it.isNew  ? tr(STR_POSTER_MARK_NEW)
                       : it.locked ? tr(STR_POSTER_LOCKED)
                       : it.current ? tr(STR_POSTER_MARK_NOW)
                                    : nullptr;
    if (mark) drawMark(tx + kMarkInset, ty + kMarkInset, mark);
    if (it.favorite) {
      const int fx = tx + tw - kMarkInset - kFavDot;
      chrome::fillCircle(renderer, fx - 2, ty + kMarkInset - 2, kFavDot + 4, false);
      chrome::fillCircle(renderer, fx, ty + kMarkInset, kFavDot, true);
    }
    const auto title = renderer.truncatedText(SMALL_FONT_ID, it.title, spanW);
    renderer.drawText(SMALL_FONT_ID, cx + (spanW - renderer.getTextWidth(SMALL_FONT_ID, title.c_str())) / 2,
                      cy + thumbH + kGap / 4, title.c_str());
    addTarget(Rect{cx, cy, spanW, cellH}, Action::Item, c);
  }
  if (pages_ > 1) chrome::pageDots(renderer, Rect{0, gridBottom + kGap, w, dotsH}, pages_, page_);
}

void HuabaoActivity::drawSettings(int y) {
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const int contentW = w - side * 2;
  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int bodyH = lineH(renderer, UI_10_FONT_ID);
  char storage[64];
  {
    const unsigned tenths = static_cast<unsigned>((stats_.bytes * 10 + 512 * 1024) / (1024 * 1024));
    char size[24];
    snprintf(size, sizeof(size), "%u.%u MB", tenths / 10, tenths % 10);
    snprintf(storage, sizeof(storage), tr(STR_POSTER_STORAGE_FMT), stats_.count, size);
  }
  for (int row = 0; row < kSettingRows; ++row) {
    const char* label = "";
    const char* hint = nullptr;
    const char* value = nullptr;
    int toggle = -1;
    switch (row) {
      case 0:
        label = tr(STR_POSTER_SET_DEFAULT);
        value = I18N.get(sleepModeLabel(SETTINGS.sleepScreen));
        break;
      case 1:
        label = tr(STR_POSTER_SET_PUSH);
        value = pushLabel(settings_.push);
        break;
      case 2:
        label = tr(STR_POSTER_SET_LOCK_APPS);
        hint = tr(STR_POSTER_SET_LOCK_APPS_HINT);
        toggle = settings_.lockBeatsApps ? 1 : 0;
        break;
      case 3:
        label = tr(STR_POSTER_SET_ROTATE);
        value = settings_.rotateLeft ? tr(STR_POSTER_ROTATE_LEFT) : tr(STR_POSTER_ROTATE_RIGHT);
        break;
      case 4:
        label = tr(STR_POSTER_SET_BADGE);
        hint = tr(STR_POSTER_SET_BADGE_HINT);
        toggle = settings_.badge ? 1 : 0;
        break;
      case 5:
        label = tr(STR_POSTER_SET_CLEANUP);
        hint = tr(STR_POSTER_SET_CLEANUP_HINT);
        value = cleanupLabel(settings_.cleanup);
        break;
      default:
        label = tr(STR_POSTER_SET_STORAGE);
        hint = storage;
        break;
    }
    const int rowH = kRowH + (hint ? smallH : 0);
    const int textTop = y + (rowH - bodyH - (hint ? smallH : 0)) / 2;
    int controlsW = 0;
    if (toggle >= 0) {
      const char* state = toggle ? tr(STR_STATE_ON) : tr(STR_STATE_OFF);
      const int pw = std::max(chrome::kTouch * 3 / 2, chrome::pillWidth(renderer, SMALL_FONT_ID, state));
      chrome::pill(renderer, Rect{w - side - pw, y + (rowH - kPillH) / 2, pw, kPillH}, SMALL_FONT_ID, state, toggle == 1);
      controlsW = pw + kGap;
    } else if (row == kSettingRows - 1) {
      const char* clear = tr(STR_POSTER_CLEAR_EXPIRED);
      const int pw = chrome::pillWidth(renderer, SMALL_FONT_ID, clear);
      const Rect pill{w - side - pw, y + (rowH - kPillH) / 2, pw, kPillH};
      chrome::pill(renderer, pill, SMALL_FONT_ID, clear, false);
      addTarget(pill, Action::ClearExpired);
      controlsW = pw + kGap;
    } else if (value) {
      chrome::chevron(renderer, w - side, y + rowH / 2);
      const auto text = renderer.truncatedText(UI_10_FONT_ID, value, contentW / 2);
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, text.c_str());
      renderer.drawText(UI_10_FONT_ID, w - side - chrome::kChevronWidth - kGap - vw, y + (rowH - bodyH) / 2,
                        text.c_str());
      controlsW = vw + chrome::kChevronWidth + kGap * 2;
    }
    const int labelW = contentW - controlsW;
    renderer.drawText(UI_10_FONT_ID, side, textTop, renderer.truncatedText(UI_10_FONT_ID, label, labelW).c_str());
    if (hint)
      renderer.drawText(SMALL_FONT_ID, side, textTop + bodyH,
                        renderer.truncatedText(SMALL_FONT_ID, hint, labelW).c_str());
    if (row != kSettingRows - 1) addTarget(Rect{side, y, contentW, rowH}, Action::Setting, row);
    chrome::rule(renderer, side, y + rowH - chrome::kHairline, contentW);
    y += rowH;
  }
}

void HuabaoActivity::drawPreview() {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  const auto& m = UITheme::getInstance().getMetrics();
  const int side = m.contentSidePadding;
  // As the panel shows it at sleep: a landscape poster stays turned (向左 the other way).
#if BOBO_DISPLAY_INK4
  // The picture in the panel's greys, full screen (paintPreviewInk); a popup over it keeps the 1-bit thumbnail.
  const bool flip = preview_.landscape && settings_.rotateLeft;
  const bool ink = !(popup_ && popup_->isActive()) && display.supportsInk4() && !display.isInverted() &&
                   preview_.path[0] && paintPreviewInk(renderer, preview_.path, flip);
  if (g_previewInk) {
    g_previewInk->active = ink;
    g_previewInk->holeCount = 0;
  }
  const poster::Thumb* t = !ink && preview_.path[0] ? thumbFor(preview_.path, w, h, false) : nullptr;
  if (ink) {
    // drawn into the ink canvas; render() shows it with the 1-bit chrome on top
  } else if (t) {
#else
  const poster::Thumb* t = preview_.path[0] ? thumbFor(preview_.path, w, h, false) : nullptr;
  const bool flip = preview_.landscape && settings_.rotateLeft;
  if (t) {
#endif
    if (flip) renderer.setOrientation(GfxRenderer::Orientation::PortraitInverted);
    poster::drawThumb(renderer, *t, (w - t->w) / 2, (h - t->h) / 2);
    if (flip) renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  } else {
    drawWrapped(UI_10_FONT_ID, side, h / 2, w - side * 2, tr(STR_POSTER_BROKEN), 2, true);
  }
  const bool touch = mappedInput.hasTouch();
  // Touch: a tap on the picture shows or hides the details (the buttons sit on top).
  if (touch) addTarget(Rect{0, 0, w, h}, Action::ToggleInfo);
  if (touch && !previewInfo_) return;

  const char* backLabel = tr(STR_BACK);
  const Rect close{side / 2, m.topPadding + kGap, chrome::pillWidth(renderer, UI_10_FONT_ID, backLabel), kPillH};
  chrome::pill(renderer, close, UI_10_FONT_ID, backLabel, false);
  addTarget(close, Action::Close);
#if BOBO_DISPLAY_INK4
  addInkHole(close);
#endif

  const int smallH = lineH(renderer, SMALL_FONT_ID);
  const int titleH = lineH(renderer, UI_12_FONT_ID);
  const int cardH = kGap * 2 + titleH + kGap / 2 + smallH + kSection + kPillH + kGap * 2;
  const Rect card{side / 2, h - cardH - side / 2, w - side, cardH};
  chrome::card(renderer, card, true);
#if BOBO_DISPLAY_INK4
  addInkHole(card);
#endif
  int y = card.y + kGap * 2;
  const int textW = card.width - kGap * 4;
  renderer.drawText(UI_12_FONT_ID, card.x + kGap * 2, y,
                    renderer.truncatedText(UI_12_FONT_ID, preview_.title, textW, EpdFontFamily::BOLD).c_str(), true,
                    EpdFontFamily::BOLD);
  y += titleH + kGap / 2;
  char meta[200];
  char when[48];
  formatWhen(preview_.until, when, sizeof(when));
  const char* source = preview_.ref.kind == poster::Ref::Kind::Image ? tr(STR_POSTER_FILTER_IMAGES)
                       : preview_.source[0]                          ? preview_.source
                                                                     : tr(STR_POSTER_SOURCE_LOCAL);
  if (when[0]) {
    char until[64];
    snprintf(until, sizeof(until), tr(STR_POSTER_UNTIL_FMT), when);
    snprintf(meta, sizeof(meta), "%s · %s", source, until);
  } else {
    snprintf(meta, sizeof(meta), "%s", source);
  }
  renderer.drawText(SMALL_FONT_ID, card.x + kGap * 2, y,
                    renderer.truncatedText(SMALL_FONT_ID, meta, textW).c_str());
  y += smallH + kSection;

  const char* fav = previewFavorite_ ? tr(STR_POSTER_UNFAVORITE) : tr(STR_POSTER_FAVORITE);
  if (preview_.ref.kind == poster::Ref::Kind::Image) {
    const char* labels[] = {tr(STR_POSTER_SET_LOCK), tr(STR_POSTER_DELETE), tr(STR_POSTER_SOURCE)};
    const bool solid[] = {true, false, false};
    const Action actions[] = {Action::SetLock, Action::Delete, Action::Source};
    pillRow(y, labels, solid, actions, 3);
  } else if (preview_.pending) {
    const char* labels[] = {tr(STR_POSTER_APPLY), tr(STR_POSTER_IGNORE), fav, tr(STR_POSTER_SOURCE)};
    const bool solid[] = {true, false, false, false};
    const Action actions[] = {Action::Apply, Action::Ignore, Action::Favorite, Action::Source};
    pillRow(y, labels, solid, actions, 4);
  } else {
    const char* labels[] = {tr(STR_POSTER_SET_LOCK), fav, tr(STR_POSTER_DELETE), tr(STR_POSTER_SOURCE)};
    const bool solid[] = {true, false, false, false};
    const Action actions[] = {Action::SetLock, Action::Favorite, Action::Delete, Action::Source};
    pillRow(y, labels, solid, actions, 4);
  }
}

void HuabaoActivity::drawBanner() {
  if (banner_.empty()) return;
  const int w = renderer.getScreenWidth();
  const int side = UITheme::getInstance().getMetrics().contentSidePadding;
  const auto text = renderer.truncatedText(UI_10_FONT_ID, banner_.c_str(), w - side * 2 - kGap * 4);
  const int pw = chrome::pillWidth(renderer, UI_10_FONT_ID, text.c_str());
  const int bottom = previewing_ ? renderer.getScreenHeight() / 2 : contentBottom() - chrome::kTouch - kGap;
  chrome::pill(renderer, Rect{(w - pw) / 2, bottom - kPillH, pw, kPillH}, UI_10_FONT_ID, text.c_str(), true);
#if BOBO_DISPLAY_INK4
  if (previewing_) addInkHole(Rect{(w - pw) / 2, bottom - kPillH, pw, kPillH});
#endif
}

void HuabaoActivity::render(RenderLock&&) {
  targets_.clear();
  renderer.clearScreen();
  if (previewing_) {
    drawPreview();
  } else {
    const auto& m = UITheme::getInstance().getMetrics();
    GUI.drawHeader(renderer, Rect{0, m.topPadding, renderer.getScreenWidth(), m.headerHeight},
                   tr(STR_POSTER_APP_NAME), nullptr, true);
    int y = contentTop() + kGap;
    drawTabs(y);
    y += kSegH + kSection;
    switch (tab_) {
      case Tab::Current:
        drawCurrent(y);
        break;
      case Tab::Library:
        drawLibrary(y);
        break;
      case Tab::Settings:
        drawSettings(y);
        break;
    }
  }
  drawBanner();

  if (popup_ && popup_->isActive()) {
    popup_->processRender(renderer, mappedInput);
    return;
  }
  if (!mappedInput.hasTouch() && !targets_.empty()) {
    selected_ = std::clamp(selected_, 0, static_cast<int>(targets_.size()) - 1);
    const Rect& r = targets_[selected_].rect;
    renderer.drawRoundedRect(r.x - kRingGap, r.y - kRingGap, r.width + kRingGap * 2, r.height + kRingGap * 2,
                             chrome::kStroke, chrome::kSmallRadius, true);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  const HalDisplay::RefreshMode mode = needHalf_ ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
  needHalf_ = false;
#if BOBO_DISPLAY_INK4
  if (previewing_ && previewInkActive()) {
    // One refresh: the picture's greys where the 1-bit frame (the chrome) is white (HALF = GC16 on open/close).
    clearInkHoles(renderer);
    display.displayInk4(g_previewInk->canvas.get(), mode);
    return;
  }
#endif
  renderer.displayBuffer(mode);
}
