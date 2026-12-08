#include "CapsuleRecordActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>

#include "CapsulePhotoActivity.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "ai/CapsuleRecorder.h"
#include "camera/Camera.h"
#include "camera/CameraUi.h"
#include "components/AiKeyAnchor.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace {

namespace capsule = voice::capsule;
using Button = MappedInputManager::Button;

// Fast refreshes stay sparse: on the Plus a panel refresh can starve the mic task.
constexpr uint32_t kRefreshMs = ui::pick(1000u, 2000u);
// A notice stays up at least this long, and until the key is let go.
constexpr uint32_t kNoticeMs = 1500;
// Longest wait for the save; past it the recording finishes in the background.
constexpr uint32_t kSaveWaitMs = 3000;

// The photo prompt (camera units):
// a white disc where the bubble began, the countdown ring, a black disc with the
// camera, and a note beside it. One fast refresh a second while the ring fills.
constexpr uint32_t kPromptSteps = 5;
constexpr uint32_t kPromptMs = kPromptSteps * 1000;
constexpr int kPromptOuter = ui::px(62);
constexpr int kPromptRing = ui::px(54);
constexpr int kPromptRingWidth = ui::px(5);
constexpr int kPromptDisc = ui::px(40);
constexpr int kNoteGap = ui::px(14);
constexpr int kNotePad = ui::px(16);
constexpr int kNoteHeight = ui::px(76);
constexpr int kNoteRadius = ui::px(16);

struct Prompt {
  int cx, cy;
  Rect note;
};

Prompt promptAt(const GfxRenderer& renderer, const AiKeyAnchor& anchor) {
  const aikey::Bounds v = aikey::viewable(renderer);
  const Rect start = aikey::bubbleRect(renderer, anchor, 0);
  int cx = start.x + start.width / 2;
  int cy = start.y + start.height / 2;
  if (anchor.edge == AiKeyAnchor::Edge::Right) cx = v.right - aikey::kEdgeGap - kPromptOuter;
  if (anchor.edge == AiKeyAnchor::Edge::Left) cx = v.left + aikey::kEdgeGap + kPromptOuter;
  if (anchor.edge == AiKeyAnchor::Edge::Top) cy = v.top + aikey::kEdgeGap + kPromptOuter;
  if (anchor.edge == AiKeyAnchor::Edge::Bottom) cy = v.bottom - aikey::kEdgeGap - kPromptOuter;
  cx = std::clamp(cx, v.left + kPromptOuter, v.right - kPromptOuter);
  cy = std::clamp(cy, v.top + kPromptOuter, v.bottom - kPromptOuter);
  const int w = std::max(renderer.getTextWidth(UI_10_FONT_ID, tr(STR_CAM_PROMPT_TITLE)),
                         renderer.getTextWidth(SMALL_FONT_ID, tr(STR_CAM_PROMPT_HINT))) +
                2 * kNotePad;
  Rect note{0, cy - kNoteHeight / 2, w, kNoteHeight};
  switch (anchor.edge) {
    case AiKeyAnchor::Edge::Right:
      note.x = cx - kPromptOuter - kNoteGap - w;
      break;
    case AiKeyAnchor::Edge::Left:
      note.x = cx + kPromptOuter + kNoteGap;
      break;
    case AiKeyAnchor::Edge::Top:
      note.x = cx - w / 2;
      note.y = cy + kPromptOuter + kNoteGap;
      break;
    case AiKeyAnchor::Edge::Bottom:
      note.x = cx - w / 2;
      note.y = cy - kPromptOuter - kNoteGap - kNoteHeight;
      break;
  }
  note.x = std::clamp(note.x, v.left + aikey::kEdgeGap, std::max(v.left, v.right - aikey::kEdgeGap - w));
  return {cx, cy, note};
}

const char* failureText(const capsule::Blocker why) {
  switch (why) {
    case capsule::Blocker::MicBusy:
      return tr(STR_CAPSULE_MIC_BUSY);
    case capsule::Blocker::LowMemory:
      return tr(STR_CAPSULE_LOW_MEMORY);
    case capsule::Blocker::QueueFull:
      return tr(STR_CAPSULE_QUEUE_FULL);
    default:
      return tr(STR_CAPSULE_FAILED);
  }
}

}  // namespace

void CapsuleRecordActivity::onEnter() {
  Activity::onEnter();
  enteredAt_ = stageAt_ = bobo::time::millis();
  bubbleMs_ = 0;
  readyBuzzed_ = false;
  if (!photoName_.empty()) {  // CAM:PROMPT
    stage_ = Stage::PhotoPrompt;
    requestUpdate();
    return;
  }
  const capsule::Blocker why = capsule::start(startedAtUnixMs_, ref_[0] ? ref_ : nullptr);
  if (why != capsule::Blocker::None) {
    showNotice(failureText(why));
    return;
  }
  requestUpdate();
}

void CapsuleRecordActivity::onExit() {
  // Never waits: the recording task saves on its own.
  capsule::stop();
  Activity::onExit();
}

bool CapsuleRecordActivity::handleHomeGesture() {
  capsule::stop();
  close();
  return true;
}

void CapsuleRecordActivity::showNotice(const char* text) {
  notice_ = text;
  stage_ = Stage::Notice;
  stageAt_ = bobo::time::millis();
  requestUpdate();
}

void CapsuleRecordActivity::close() {
  if (stage_ == Stage::Closed) return;
  stage_ = Stage::Closed;
  finish();
}

void CapsuleRecordActivity::loop() {
  // Another press while the page closes must not reach the screen underneath.
  if (mappedInput.wasPressed(Button::Confirm)) mappedInput.swallowRelease(Button::Confirm);
  const uint32_t now = bobo::time::millis();
  switch (stage_) {
    case Stage::Recording: {
      const auto status = capsule::status();
      const bool live = status == capsule::Status::Starting || status == capsule::Status::Ready ||
                        status == capsule::Status::Recording;
      // The hold: the key down; latched (started by a tap): until a tap or a key press, whose release stays here.
      bool held = mappedInput.isPressed(Button::Confirm);
      if (latched_) {
        int tx = 0, ty = 0;
        held = !mappedInput.wasScreenTapped(tx, ty);
        for (const Button b : {Button::Back, Button::Confirm, Button::Left, Button::Right, Button::Up, Button::Down}) {
          if (held && mappedInput.wasPressed(b, false)) {
            mappedInput.swallowRelease(b);
            held = false;
          }
        }
      }
      if (!held || !live || now - enteredAt_ >= capsule::kMaxMs) {
        capsule::stop();
        stage_ = Stage::Saving;
        stageAt_ = now;
        return;
      }
      // The one buzz of the hold: the microphone is live, speak now. A key let
      // go before this gets none.
      if (!readyBuzzed_ && status != capsule::Status::Starting) {
        readyBuzzed_ = true;
        haptic_feedback::touchAction(true);
      }
      const uint32_t shown = (now - enteredAt_) / kRefreshMs * kRefreshMs;
      const AiKeyAnchor anchor = aiKeyAnchor(renderer);
      if (aikey::bubbleLength(renderer, anchor, shown) != aikey::bubbleLength(renderer, anchor, bubbleMs_)) {
        bubbleMs_ = shown;
        requestUpdate();
      }
      return;
    }
    case Stage::Saving:
      switch (capsule::status()) {
        case capsule::Status::Saved:
          haptic_feedback::touchAction();
          // Added to the capsule on screen: say so (a photo goes with a new capsule only).
          if (ref_[0]) {
            showNotice(tr(STR_CAPSULE_APPENDED));
            return;
          }
          if (!offerPhoto()) close();
          return;
        case capsule::Status::TooShort:
          showNotice(tr(STR_CAPSULE_TOO_SHORT));
          return;
        case capsule::Status::Failed:
          showNotice(failureText(capsule::failure()));
          return;
        default:
          if (now - stageAt_ >= kSaveWaitMs) close();
          return;
      }
    case Stage::PhotoPrompt: {
      int x = 0;
      int y = 0;
      const bool tapped = mappedInput.wasScreenTapped(x, y);
      const Prompt p = promptAt(renderer, aiKeyAnchor(renderer));
      const bool onCamera = tapped && (x - p.cx) * (x - p.cx) + (y - p.cy) * (y - p.cy) <= kPromptOuter * kPromptOuter;
      if (mappedInput.wasPressed(Button::Confirm) || onCamera) {
        openPhoto();
        return;
      }
      if (tapped || mappedInput.wasReleased(Button::Back) || now - stageAt_ >= kPromptMs) {
        close();
        return;
      }
      const uint32_t step = (now - stageAt_) / 1000;
      if (step != promptStep_) {
        promptStep_ = step;
        requestUpdate();
      }
      return;
    }
    case Stage::Photo:
      return;
    case Stage::Notice:
      if (now - stageAt_ >= kNoticeMs && !mappedInput.isPressed(Button::Confirm)) close();
      return;
    case Stage::Closed:
      return;
  }
}

// Camera units: the prompt for a photo to go with the recording just saved. The
// first time on a unit that has never looked, the camera is probed here (on
// battery only; a few seconds, once).
bool CapsuleRecordActivity::offerPhoto() {
  camera::probeIfUnknown();
  const char* name = capsule::savedName();
  if (!camera::present() || !name[0]) return false;
  photoName_ = name;
  stage_ = Stage::PhotoPrompt;
  stageAt_ = bobo::time::millis();
  promptStep_ = 0;
  requestUpdate();
  return true;
}

void CapsuleRecordActivity::openPhoto() {
  auto page = makeUniqueNoThrow<CapsulePhotoActivity>(renderer, mappedInput, photoName_);
  if (!page) {
    close();
    return;
  }
  stage_ = Stage::Photo;
  startActivityForResult(std::move(page), [this](const ActivityResult&) { close(); });
}

void CapsuleRecordActivity::renderPhotoPrompt() {
  namespace chrome = ui::chrome;
  const AiKeyAnchor anchor = aiKeyAnchor(renderer);
  // The bubble goes; the prompt takes its place.
  const Rect bubble = aikey::bubbleRect(renderer, anchor, bubbleMs_);
  constexpr int halo = aikey::kHalo;
  renderer.fillRect(bubble.x - halo, bubble.y - halo, bubble.width + 2 * halo, bubble.height + 2 * halo, false);
  const Prompt p = promptAt(renderer, anchor);
  chrome::fillCircle(renderer, p.cx - kPromptOuter, p.cy - kPromptOuter, 2 * kPromptOuter, false);
  chrome::strokeCircle(renderer, p.cx - kPromptRing, p.cy - kPromptRing, 2 * kPromptRing, 1);
  camera::ui::drawArc(renderer, p.cx, p.cy, kPromptRing, kPromptRingWidth,
                      static_cast<float>(std::min(promptStep_ + 1, kPromptSteps)) / kPromptSteps);
  chrome::fillCircle(renderer, p.cx - kPromptDisc, p.cy - kPromptDisc, 2 * kPromptDisc);
  camera::ui::drawGlyph(renderer, p.cx, p.cy, 1.5f, false);
  chrome::card(renderer, p.note, false, kNoteRadius);
  renderer.drawRoundedRect(p.note.x, p.note.y, p.note.width, p.note.height, 2, kNoteRadius, true);
  renderer.drawText(UI_10_FONT_ID, p.note.x + kNotePad, p.note.y + ui::px(10), tr(STR_CAM_PROMPT_TITLE));
  renderer.drawText(SMALL_FONT_ID, p.note.x + kNotePad, p.note.y + ui::px(44), tr(STR_CAM_PROMPT_HINT));
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void CapsuleRecordActivity::render(RenderLock&&) {
  if (stage_ == Stage::Notice) {
    GUI.drawPopup(renderer, notice_);
    return;
  }
  if (stage_ == Stage::PhotoPrompt) {
    renderPhotoPrompt();
    return;
  }
  if (stage_ != Stage::Recording) return;
  // Drawn over the retained frame of the screen underneath; its repaint after
  // the pop removes the bubble.
  namespace chrome = ui::chrome;
  const AiKeyAnchor anchor = aiKeyAnchor(renderer);
  const Rect bubble = aikey::bubbleRect(renderer, anchor, bubbleMs_);
  constexpr int halo = aikey::kHalo;
  chrome::fillCapsule(renderer,
                      Rect{bubble.x - halo, bubble.y - halo, bubble.width + 2 * halo, bubble.height + 2 * halo}, false);
  chrome::fillCapsule(renderer, bubble);
  Rect bar;
  for (int i = 0; aikey::bubbleBar(bubble, anchor.edge, i, bar); ++i) chrome::fillCapsule(renderer, bar, false);
  if (ref_[0]) renderAppendLabel();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

// An addition: 追加到：<title> in a card at the top, so the user knows where the words go.
void CapsuleRecordActivity::renderAppendLabel() {
  namespace chrome = ui::chrome;
  const auto& m = UITheme::getInstance().getMetrics();
  const aikey::Bounds v = aikey::viewable(renderer);
  const int pad = ui::px(14);
  const int maxW = v.right - v.left - 2 * aikey::kEdgeGap;
  char text[160];
  snprintf(text, sizeof(text), tr(STR_CAPSULE_APPEND_TO_FMT),
           refTitle_.empty() ? tr(STR_CAPSULE_THIS_ONE) : refTitle_.c_str());
  const std::string shown = renderer.truncatedText(UI_10_FONT_ID, text, maxW - 2 * pad);
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int w = renderer.getTextWidth(UI_10_FONT_ID, shown.c_str()) + 2 * pad;
  const int h = lineH + 2 * ui::px(10);
  // At the top, under the status strip; at the bottom when the bubble grows from the top edge.
  const bool atTop = aiKeyAnchor(renderer).edge != AiKeyAnchor::Edge::Top;
  const int y = atTop ? std::max(v.top, static_cast<int>(m.topPadding)) + aikey::kEdgeGap : v.bottom - aikey::kEdgeGap - h;
  const Rect card{(v.left + v.right - w) / 2, y, w, h};
  chrome::card(renderer, card, false, ui::px(12));
  renderer.drawRoundedRect(card.x, card.y, card.width, card.height, 2, ui::px(12), true);
  renderer.drawText(UI_10_FONT_ID, card.x + pad, card.y + ui::px(10), shown.c_str());
}
