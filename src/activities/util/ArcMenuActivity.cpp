#include "ArcMenuActivity.h"

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/os.h>

#include <cmath>

#include "HapticFeedback.h"
#include "components/BraunKeys.h"
#include "components/BrandArt.h"
#include "components/HeaderBackTapTarget.h"
#include "components/UiDensity.h"
#include "components/icons/controlCenterIcons.h"
#include "pet/PetArt.h"

namespace {
using arcmenu::Action;
using arcmenu::Item;
using Button = MappedInputManager::Button;

// The 3.97" numbers, or the 4.7" ones (also the SiFli port: the same 684 x 1216 logical screen).
constexpr arcmenu::Spec kSpec = ui::pick(arcmenu::kSpecS3, arcmenu::kSpecPlus);

int ir(const float v) { return static_cast<int>(std::lround(v)); }

// 团子 as the menu shows it: the base sprite "happy" (assets/pet/base/01_happy.png via PetSprites.h).
pet::Pose petPose() {
  pet::Pose p;
  p.face = pet::Face::Happy;
  p.form = "dango";
  return p;
}

// A filled ring rIn < d <= rOut around (cx, cy), row spans at pixel centres.
void ring(const GfxRenderer& r, const float cx, const float cy, const float rIn, const float rOut, const bool black) {
  const int y0 = static_cast<int>(std::floor(cy - rOut)), y1 = static_cast<int>(std::ceil(cy + rOut));
  for (int y = y0; y <= y1; ++y) {
    const float dy = y + 0.5f - cy;
    if (dy * dy > rOut * rOut) continue;
    const float wo = std::sqrt(rOut * rOut - dy * dy);
    const float wi = dy * dy < rIn * rIn ? std::sqrt(rIn * rIn - dy * dy) : 0.0f;
    // Pixels whose centre x + 0.5 lies in [cx - wo, cx - wi) and (cx + wi, cx + wo].
    const int a0 = static_cast<int>(std::ceil(cx - wo - 0.5f)), a1 = static_cast<int>(std::ceil(cx - wi - 0.5f));
    const int b0 = static_cast<int>(std::floor(cx + wi - 0.5f)) + 1, b1 = static_cast<int>(std::floor(cx + wo - 0.5f)) + 1;
    if (wi <= 0.0f) {
      if (b1 > a0) r.fillRect(a0, y, b1 - a0, 1, black);
      continue;
    }
    if (a1 > a0) r.fillRect(a0, y, a1 - a0, 1, black);
    if (b1 > b0) r.fillRect(b0, y, b1 - b0, 1, black);
  }
}
}  // namespace

ArcMenuActivity::ArcMenuActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const arcmenu::Hand hand,
                                 const bool byKeys, const Activity* under, const bool underPending,
                                 const uint32_t openedAtMs)
    : Activity("ArcMenu", renderer, mappedInput),
      machine_(byKeys),
      under_(under),
      underPending_(underPending),
      openedAt_(openedAtMs) {
  const pet::ArtRect pet =
      pet::activeArt().drawCentered(nullptr, petPose(), 0.0f, 0.0f, kSpec.petScale, kSpec.petHalo);
  layout_ = arcmenu::layout(kSpec, hand, renderer.getScreenWidth(), renderer.getScreenHeight(), pet.w, pet.h);
  // The push clears the page's header tap targets; a page that keeps its pixels does not draw them again.
  headerBack_[0] = HeaderBackTapTarget::x;
  headerBack_[1] = HeaderBackTapTarget::y;
  headerBack_[2] = HeaderBackTapTarget::w;
  headerBack_[3] = HeaderBackTapTarget::h;
  headerAction_[0] = HeaderActionTapTarget::x;
  headerAction_[1] = HeaderActionTapTarget::y;
  headerAction_[2] = HeaderActionTapTarget::w;
  headerAction_[3] = HeaderActionTapTarget::h;
}

void ArcMenuActivity::onEnter() {
  Activity::onEnter();
  const auto& b = layout_.bounds;
  LOG_INF("ARC", "open hand=%s by=%s box=%d,%d %dx%d", layout_.hand == arcmenu::Hand::Left ? "left" : "right",
          machine_.armed() ? "swipe" : "keys", b.x, b.y, b.w, b.h);
  requestUpdate();
}

bool ArcMenuActivity::restoresFrame() const {
  // After the full refresh (one GC16 of the restored frame, onExit) the page draws itself again for its greys.
  return saved_ && underRendered_ && !underPending_ && chosen_ != Item::Refresh;
}

void ArcMenuActivity::onExit() {
  if (closing_ && saved_) {
    const auto& b = layout_.bounds;
    renderer.waitRefreshComplete();
    renderer.copyBufferToRegion(b.x, b.y, b.w, b.h, saved_.get(), savedBytes_);
    if (chosen_ == Item::Refresh) {
      // 全刷: the page's own pixels with the clean waveform now (GC16, the whole glass), then the page draws itself
      // once more for its greys (restoresFrame() is false). Not GfxRenderer::promoteNextRefresh: on SiFli the
      // reader's 16-level page goes out through HalDisplay::displayInk4, which never takes a promoted mode.
      renderer.displayBuffer(HalDisplay::FULL_REFRESH);
      LOG_INF("ARC", "full refresh: close->clean %lu ms", static_cast<unsigned long>(bobo::os::now_ms() - closeAt_));
    } else if (chosen_ == Item::None && shown_ && restoresFrame()) {
      // Closed: the same pixels back, the platform's fast waveform - only what the menu changed is driven (ESP32:
      // the differential FAST LUT; SiFli: the row diff, DU, and GL16_FAST where a grey page's pixels come back).
      // A page that repaints instead (restoresFrame() false) shows itself.
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      LOG_INF("ARC", "closed: close->restored %lu ms", static_cast<unsigned long>(bobo::os::now_ms() - closeAt_));
    }
    // AI chat / capsule: their page's first refresh shows the restored pixels with it.
    if (restoresFrame()) {
      HeaderBackTapTarget::set(headerBack_[0], headerBack_[1], headerBack_[2], headerBack_[3]);
      HeaderActionTapTarget::set(headerAction_[0], headerAction_[1], headerAction_[2], headerAction_[3]);
    }
  }
  saved_.reset();
  menu_.reset();
  savedBytes_ = 0;
  Activity::onExit();
}

bool ArcMenuActivity::anyKeyDown() const {
  for (const Button b : {Button::Back, Button::Confirm, Button::Left, Button::Right, Button::Up, Button::Down})
    if (mappedInput.isPressed(b)) return true;
  return false;
}

void ArcMenuActivity::loop() {
  if (closing_) return;
  if (!machine_.armed()) {
    // Opened by the chord: its keys are still down (on SiFli KEY2's hold would even become Confirm). Nothing
    // counts until every key is up.
    if (anyKeyDown()) return;
    machine_.keysIdle();
  }
  int x = 0, y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    apply(machine_.tap(layout_, x, y));
    return;
  }
  if (mappedInput.wasBackGesture()) {
    apply(machine_.back());
    return;
  }
  // Up / Down: the machine moves the highlight on a release, activates on both down.
  Action a = Action::None;
  if (mappedInput.wasPressed(Button::Up, false)) a = machine_.upPressed();
  if (a == Action::None && mappedInput.wasPressed(Button::Down, false)) a = machine_.downPressed();
  if (a == Action::None && mappedInput.wasReleased(Button::Up, false)) a = machine_.upReleased();
  if (a == Action::None && mappedInput.wasReleased(Button::Down, false)) a = machine_.downReleased();
  if (a != Action::None) {
    if (a == Action::Activate) {
      mappedInput.swallowRelease(Button::Up);
      mappedInput.swallowRelease(Button::Down);
    }
    apply(a);
    return;
  }
  // Any other key closes; its release must not reach the page underneath.
  for (const Button b : {Button::Back, Button::Confirm, Button::Left, Button::Right}) {
    if (mappedInput.wasPressed(b, false)) {
      mappedInput.swallowRelease(b);
      apply(machine_.otherKey());
      return;
    }
  }
}

void ArcMenuActivity::apply(const Action action) {
  switch (action) {
    case Action::Redraw:
      requestUpdate();
      break;
    case Action::Close:
      close(Item::None);
      break;
    case Action::Activate:
      haptic_feedback::touchAction();
      close(machine_.chosen());
      break;
    default:
      break;
  }
}

void ArcMenuActivity::close(const Item item) {
  if (closing_) return;
  closing_ = true;
  chosen_ = item;
  closeAt_ = bobo::os::now_ms();
  LOG_INF("ARC", "close item=%d", static_cast<int>(item));
  finish();
}

void ArcMenuActivity::draw(uint32_t* bandMs, uint32_t* glyphMs, uint32_t* petMs) const {
  const arcmenu::Layout& l = layout_;
  const auto& b = l.bounds;
  const uint32_t t0 = bobo::os::now_ms();
  // The band, its edge, the track and the discs (the mockup's raster rule, components/ArcMenu.h).
  const arcmenu::Raster raster(l);
  for (int y = b.y; y < b.y + b.h; ++y)
    raster.row(y, b.x, b.x + b.w, [this, y](const int x, const int len, const arcmenu::Paint p) {
      renderer.fillRect(x, y, len, 1, p == arcmenu::Paint::Black);
    });
  const uint32_t t1 = bobo::os::now_ms();
  // Glyphs, white on the black keys: AI chat and the capsule from the brand art, the control center's refresh-cw.
  const int s = l.s.brand;
  brand::icon(renderer, brand::Icon::Assistant, ir(l.keyX[0] - s / 2.0f), ir(l.keyY[0] - s / 2.0f), s, false);
  brand::icon(renderer, brand::Icon::Capsule, ir(l.keyX[1] - s / 2.0f), ir(l.keyY[1] - s / 2.0f), s, false);
  const freeink::Icon& refresh = icon_cc_q_refresh;
  const int d = l.s.disc, sx = ir(l.keyX[2] - d / 2.0f), sy = ir(l.keyY[2] - d / 2.0f);
  ui::keys::drawBits(renderer, refresh.bits, refresh.w, refresh.h, sx + (d - refresh.w) / 2, sy + (d - refresh.h) / 2,
                     false);
  const uint32_t t2 = bobo::os::now_ms();
  // 团子 inside the track, with its white halo over the page.
  pet::activeArt().drawCentered(&renderer, petPose(), l.petX, l.petY, l.s.petScale, l.s.petHalo);
  const uint32_t t3 = bobo::os::now_ms();
  *bandMs = t1 - t0;
  *glyphMs = t2 - t1;
  *petMs = t3 - t2;
}

void ArcMenuActivity::drawHighlight() const {
  const int h = machine_.highlight();
  if (h < 0) return;
  const arcmenu::Layout& l = layout_;
  const float t = static_cast<float>(l.s.edge);
  if (h < arcmenu::kKeyCount) {
    // A ring outside the key's white gap, with a white margin so it reads over the page inside the track.
    const float r0 = l.s.disc / 2.0f + 2.0f * l.s.line;
    ring(renderer, l.keyX[h], l.keyY[h], r0, r0 + 2.0f * t, false);
    ring(renderer, l.keyX[h], l.keyY[h], r0 + t * 0.5f, r0 + t * 1.5f, true);
    return;
  }
  // 团子: a frame around it and its halo.
  const int m = l.s.petHalo + 2, x = l.pet.x - m, y = l.pet.y - m, w = l.pet.w + 2 * m, hh = l.pet.h + 2 * m;
  const int e = l.s.edge;
  renderer.fillRect(x, y, w, e, true);
  renderer.fillRect(x, y + hh - e, w, e, true);
  renderer.fillRect(x, y, e, hh, true);
  renderer.fillRect(x + w - e, y, e, hh, true);
}

void ArcMenuActivity::render(RenderLock&&) {
  const auto& b = layout_.bounds;
  const uint32_t t0 = bobo::os::now_ms();
  if (!shown_) {
    // The first frame: keep what the menu covers. The page's last refresh may still be scanning that frame.
    renderer.waitRefreshComplete();
    underRendered_ = activityManager.retainsFrameFor(under_);
    savedBytes_ = renderer.getRegionByteSize(b.x, b.y, b.w, b.h);
    saved_ = HalMemory::allocatePsram(savedBytes_);
    if (saved_ && !renderer.copyRegionToBuffer(b.x, b.y, b.w, b.h, saved_.get(), savedBytes_)) saved_.reset();
    if (!saved_) LOG_ERR("ARC", "no PSRAM for the %u B under the menu: the page repaints on close",
                         static_cast<unsigned>(savedBytes_));
  }
  const uint32_t t1 = bobo::os::now_ms();
  uint32_t band = 0, glyphs = 0, pet = 0;
  if (menu_) {
    // A key-mode redraw: the drawn menu without its highlight, then the highlight where it is now.
    renderer.copyBufferToRegion(b.x, b.y, b.w, b.h, menu_.get(), savedBytes_);
  } else {
    // A redraw before key mode had a copy (opened by touch, then a key): from the page's pixels up.
    if (shown_ && saved_) renderer.copyBufferToRegion(b.x, b.y, b.w, b.h, saved_.get(), savedBytes_);
    draw(&band, &glyphs, &pet);
    // Key mode moves the highlight: keep the drawn menu (PSRAM, freed on close), so a move redraws the highlight only.
    if (machine_.highlight() >= 0 && savedBytes_) {
      menu_ = HalMemory::allocatePsram(savedBytes_);
      if (menu_ && !renderer.copyRegionToBuffer(b.x, b.y, b.w, b.h, menu_.get(), savedBytes_)) menu_.reset();
    }
  }
  drawHighlight();
  const uint32_t t2 = bobo::os::now_ms();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  const uint32_t t3 = bobo::os::now_ms();
  if (!shown_)
    LOG_INF("ARC", "shown: open->visible %lu ms (wait+save %lu, band %lu, glyphs %lu, pet %lu, refresh %lu ms; saved %u B)",
            static_cast<unsigned long>(t3 - openedAt_), static_cast<unsigned long>(t1 - t0),
            static_cast<unsigned long>(band), static_cast<unsigned long>(glyphs), static_cast<unsigned long>(pet),
            static_cast<unsigned long>(t3 - t2), static_cast<unsigned>(savedBytes_));
  else
    LOG_INF("ARC", "highlight %d: %lu ms (draw %lu, refresh %lu)", machine_.highlight(),
            static_cast<unsigned long>(t3 - t0), static_cast<unsigned long>(t2 - t0), static_cast<unsigned long>(t3 - t2));
  shown_ = true;
}
