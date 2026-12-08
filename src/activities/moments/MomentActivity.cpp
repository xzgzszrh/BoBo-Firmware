#include "MomentActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Memory.h>
#include <TrustedTime.h>

#include <algorithm>
#include <cstdio>
#include <variant>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "MomentsUi.h"
#include "activities/ai/CapsulePhotoActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "ai/CapsuleRecorder.h"
#include "camera/CameraUi.h"
#include "components/AiKeyAnchor.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
namespace {

namespace capsule = voice::capsule;
namespace chrome = ui::chrome;
using Button = MappedInputManager::Button;

constexpr int kSide = ui::px(24);
constexpr int kGap = ui::px(12);
constexpr int kSendHeight = ui::px(52);
constexpr int kPillHeight = ui::px(46);
constexpr int kDotsBand = ui::px(12);
// The bubble grows at most once a second, as on the capsule page.
constexpr uint32_t kRefreshMs = ui::pick(1000u, 2000u);
constexpr uint32_t kNoticeMs = 1500;
// Longest wait for the recorder to save; it takes a fraction of a second.
constexpr uint32_t kSaveWaitMs = 10000;

bool hit(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

const char* failureText(const capsule::Blocker why) {
  switch (why) {
    case capsule::Blocker::MicBusy:
      return tr(STR_CAPSULE_MIC_BUSY);
    case capsule::Blocker::LowMemory:
      return tr(STR_CAPSULE_LOW_MEMORY);
    default:
      return tr(STR_CAPSULE_FAILED);
  }
}

}  // namespace

void MomentActivity::onEnter() {
  Activity::onEnter();
  reload();
  if (!loaded_) {
    finish();
    return;
  }
  ensurePreview();
  requestUpdate();
}

void MomentActivity::onExit() {
  // Never waits: the recording task saves on its own.
  if (stage_ == Stage::Recording || stage_ == Stage::Saving) capsule::stop();
  if (prewarmed_) capsule::cancelPrewarm();
  Activity::onExit();
}

MomentActivity::Layout MomentActivity::layout() const {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();
  Layout l;
  l.box = CapsulePhotoActivity::photoBox(renderer);
  l.dotsY = l.box.y + l.box.height + ui::px(6);
  l.narrationY = l.box.y + l.box.height + ui::px(30);
  l.statusY = l.narrationY + ui::px(80);
  const int rowY = h - ui::px(24) - kPillHeight;
  const int half = (w - 2 * kSide - kGap) / 2;
  l.add = Rect{kSide, rowY, half, kPillHeight};
  l.remove = moment_.editable() ? Rect{w - kSide - half, rowY, half, kPillHeight}
                                : Rect{(w - half) / 2, rowY, half, kPillHeight};
  l.send = Rect{kSide, rowY - kGap - kSendHeight, w - 2 * kSide, kSendHeight};
  return l;
}

void MomentActivity::reload() {
  loaded_ = moments::load(id_, moment_);
  photo_ = std::clamp(photo_, 1, std::max(1, moment_.photos));
  mark_ = moments::ui::queueMark();
}

// The photo page leaves its preview with the photo; a photo without one (a
// MOMENTS:FAKE one) gets it here, once.
void MomentActivity::ensurePreview() {
  if (!loaded_) return;
  const std::string preview = moments::previewPath(id_, photo_);
  if (bobo::storage::exists(preview.c_str())) return;
  const Rect area = CapsulePhotoActivity::photoArea(renderer);
  moments::makeBmp(moments::photoPath(id_, photo_), preview, area.width, area.height);
}

void MomentActivity::notice(const char* text) {
  notice_ = text;
  noticeAt_ = bobo::time::millis();
  requestUpdate();
}

void MomentActivity::loop() {
  const uint32_t now = bobo::time::millis();
  switch (stage_) {
    case Stage::Armed:
      armed(now);
      return;
    case Stage::Recording:
      recording(now);
      return;
    case Stage::Saving:
      saving(now);
      return;
    case Stage::Idle:
      break;
  }
  if (notice_ && now - noticeAt_ >= kNoticeMs) {
    notice_ = nullptr;
    requestUpdate();
  }
  if (mappedInput.wasReleased(Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasPressed(Button::Confirm)) {
    mappedInput.swallowRelease(Button::Confirm);
    if (moment_.editable()) {
      stage_ = Stage::Armed;
      stageAt_ = now;
      prewarmed_ = false;
    }
    return;
  }
  int x = 0;
  int y = 0;
  if (mappedInput.wasScreenTapped(x, y)) {
    onTap(x, y);
    return;
  }
  // The queue moved on: the send may be through now.
  if (moment_.state == moments::State::Sending && moments::ui::queueMark() != mark_) {
    reload();
    requestUpdate();
  }
}

// The AI key is down: a hold of kHoldMs starts the narration (the audio module
// wakes at kPrewarmMs, as for a capsule); let go sooner, it was a tap.
void MomentActivity::armed(const uint32_t now) {
  if (!mappedInput.isPressed(Button::Confirm)) {
    stage_ = Stage::Idle;
    if (prewarmed_) capsule::cancelPrewarm();
    prewarmed_ = false;
    notice(tr(STR_MOMENT_HOLD));
    return;
  }
  const uint32_t held = now - stageAt_;
  if (!prewarmed_ && held >= capsule::kPrewarmMs) {
    prewarmed_ = true;
    capsule::prewarm();
  }
  if (held >= capsule::kHoldMs) startNarration();
}

void MomentActivity::recording(const uint32_t now) {
  const auto status = capsule::status();
  const bool live = status == capsule::Status::Starting || status == capsule::Status::Ready ||
                    status == capsule::Status::Recording;
  if (!mappedInput.isPressed(Button::Confirm) || !live || now - stageAt_ >= capsule::kMaxMs) {
    capsule::stop();
    stage_ = Stage::Saving;
    stageAt_ = now;
    return;
  }
  // The one buzz of the hold: the microphone is live.
  if (!readyBuzzed_ && status != capsule::Status::Starting) {
    readyBuzzed_ = true;
    haptic_feedback::touchAction(true);
  }
  const uint32_t shown = (now - stageAt_) / kRefreshMs * kRefreshMs;
  const AiKeyAnchor anchor = aiKeyAnchor(renderer);
  if (aikey::bubbleLength(renderer, anchor, shown) != aikey::bubbleLength(renderer, anchor, bubbleMs_)) {
    bubbleMs_ = shown;
    requestUpdate();
  }
}

void MomentActivity::saving(const uint32_t now) {
  switch (capsule::status()) {
    case capsule::Status::Saved:
      stage_ = Stage::Idle;
      if (!moments::setNarration(id_, capsule::savedName())) {
        notice(tr(STR_CAPSULE_FAILED));
        return;
      }
      haptic_feedback::touchAction();
      reload();
      requestUpdate();
      return;
    case capsule::Status::TooShort:
      stage_ = Stage::Idle;
      notice(tr(STR_CAPSULE_TOO_SHORT));
      return;
    case capsule::Status::Failed:
      stage_ = Stage::Idle;
      notice(failureText(capsule::failure()));
      return;
    default:
      if (now - stageAt_ >= kSaveWaitMs) {
        stage_ = Stage::Idle;
        notice(tr(STR_CAPSULE_FAILED));
      }
      return;
  }
}

void MomentActivity::onTap(const int x, const int y) {
  const Layout l = layout();
  if (hit(l.box, x, y)) {
    if (moment_.photos > 1) {
      photo_ = photo_ % moment_.photos + 1;
      ensurePreview();
      requestUpdate();
    }
  } else if (moment_.editable() && hit(l.send, x, y)) {
    send();
  } else if (moment_.editable() && moment_.photos < moments::kMaxPhotos && hit(l.add, x, y)) {
    addPhoto();
  } else if (hit(l.remove, x, y)) {
    confirmRemove();
  }
}

void MomentActivity::startNarration() {
  prewarmed_ = false;  // the recording takes the audio module over (or start undoes the prewarm)
  // An upload in flight holds RAM the recorder needs, as for a capsule.
  capsule::cancelUpload();
  const int64_t now = trustedtime::trustedNow();
  const capsule::Blocker why = capsule::startInto(moments::dir(id_).c_str(), now > 0 ? now * 1000 : 0);
  if (why != capsule::Blocker::None) {
    stage_ = Stage::Idle;
    notice(failureText(why));
    return;
  }
  stage_ = Stage::Recording;
  stageAt_ = bobo::time::millis();
  bubbleMs_ = 0;
  readyBuzzed_ = false;
  requestUpdate();
}

void MomentActivity::send() {
  if (moment_.narration.empty()) {
    notice(tr(STR_MOMENT_NEED_NARRATION));
    return;
  }
  haptic_feedback::touchAction();
  if (!moments::send(id_)) {
    notice(tr(STR_MOMENT_SEND_FAILED));
    return;
  }
  reload();
  requestUpdate();
}

void MomentActivity::addPhoto() {
  auto page = makeUniqueNoThrow<CapsulePhotoActivity>(renderer, mappedInput,
                                                      CapsulePhotoActivity::Folder{moments::dir(id_)});
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult& result) {
    reload();
    if (!result.isCancelled && std::holds_alternative<FilePathResult>(result.data)) photo_ = moment_.photos;
    ensurePreview();
  });
}

void MomentActivity::confirmRemove() {
  char when[48];
  moments::ui::formatWhen(moment_.startedAt, when, sizeof(when));
  auto dialog = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_MOMENT_DELETE_CONFIRM), when);
  if (!dialog) return;
  startActivityForResult(std::move(dialog), [this](const ActivityResult& result) {
    if (result.isCancelled) return;
    moments::remove(id_);
    finish();
  });
}

void MomentActivity::drawBubble() const {
  const AiKeyAnchor anchor = aiKeyAnchor(renderer);
  const Rect bubble = aikey::bubbleRect(renderer, anchor, bubbleMs_);
  constexpr int halo = aikey::kHalo;
  chrome::fillCapsule(renderer,
                      Rect{bubble.x - halo, bubble.y - halo, bubble.width + 2 * halo, bubble.height + 2 * halo}, false);
  chrome::fillCapsule(renderer, bubble);
  Rect bar;
  for (int i = 0; aikey::bubbleBar(bubble, anchor.edge, i, bar); ++i) chrome::fillCapsule(renderer, bar, false);
}

void MomentActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const Layout l = layout();
  renderer.clearScreen();
  char when[48];
  moments::ui::formatWhen(moment_.startedAt, when, sizeof(when));
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, when, nullptr, true);

  // The photo, and which of them it is.
  renderer.drawRoundedRect(l.box.x, l.box.y, l.box.width, l.box.height, 2, ui::px(10), true);
  const Rect area = CapsulePhotoActivity::photoArea(renderer);
  if (!moments::ui::drawBmpFile(renderer, moments::previewPath(id_, photo_), area))
    camera::ui::drawGlyph(renderer, area.x + area.width / 2, area.y + area.height / 2, 2.0f, true);
  if (moment_.photos > 1) chrome::pageDots(renderer, Rect{0, l.dotsY, w, kDotsBand}, moment_.photos, photo_ - 1);

  // The narration, and what the AI key does about it.
  const bool recording = stage_ == Stage::Recording || stage_ == Stage::Saving;
  char narration[48];
  const char* title;
  const char* hint = nullptr;
  if (recording) {
    title = tr(STR_MOMENT_RECORDING);
    hint = tr(STR_MOMENT_RECORDING_SUB);
  } else if (moment_.narration.empty()) {
    title = moment_.editable() ? tr(STR_MOMENT_HOLD) : tr(STR_MOMENT_NO_NARRATION);
    if (moment_.editable()) hint = tr(STR_MOMENT_HOLD_SUB);
  } else {
    moments::ui::formatNarration(moment_.narrationMs, narration, sizeof(narration));
    title = narration;
    if (moment_.editable()) hint = tr(STR_MOMENT_REDO);
  }
  const int titleH = renderer.getLineHeight(UI_12_FONT_ID) + ui::px(6);
  renderer.drawText(UI_12_FONT_ID, kSide, l.narrationY, title);
  if (hint) renderer.drawText(SMALL_FONT_ID, kSide, l.narrationY + titleH, hint);

  // How far the send got.
  const char* status = nullptr;
  const char* detail = nullptr;
  switch (moment_.state) {
    case moments::State::Sending:
      status = tr(STR_MOMENT_WAITING);
      detail = tr(STR_MOMENT_WAITING_SUB);
      break;
    case moments::State::Journaled:
      status = tr(STR_MOMENT_DONE);
      detail = tr(STR_MOMENT_DONE_SUB);
      break;
    case moments::State::Failed:
      status = tr(STR_MOMENT_FAILED);
      detail = tr(STR_MOMENT_FAILED_SUB);
      break;
    case moments::State::Local:
      break;
  }
  if (status) {
    chrome::rule(renderer, kSide, l.statusY - ui::px(14), w - 2 * kSide);
    renderer.drawText(UI_12_FONT_ID, kSide, l.statusY, status);
    renderer.drawText(SMALL_FONT_ID, kSide, l.statusY + titleH, detail);
  }

  if (moment_.editable()) {
    chrome::pill(renderer, l.send, UI_10_FONT_ID, tr(STR_MOMENT_SEND), true);
    if (moment_.photos < moments::kMaxPhotos)
      chrome::pill(renderer, l.add, UI_10_FONT_ID, tr(STR_MOMENT_ADD_PHOTO), false);
  }
  chrome::pill(renderer, l.remove, UI_10_FONT_ID, tr(STR_DELETE), false);

  if (stage_ == Stage::Recording) drawBubble();
  if (notice_) {
    GUI.drawPopup(renderer, notice_);  // displays the frame
    return;
  }
  renderer.displayBuffer(stage_ == Stage::Idle ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}
