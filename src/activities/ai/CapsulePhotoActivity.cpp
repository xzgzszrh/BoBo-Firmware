#include "CapsulePhotoActivity.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <vector>

#include "MappedInputManager.h"
#include "ai/CapsuleQueue.h"
#include "camera/Camera.h"
#include "camera/CameraUi.h"
#include "components/UITheme.h"
#include "components/UiChrome.h"
#include "components/UiDensity.h"
#include "fontIds.h"
#include <bobo/time.h>
namespace {

using Button = MappedInputManager::Button;
namespace chrome = ui::chrome;

// The shot under review, outside the queue's directory until it is kept.
constexpr const char* kShotJpg = sdpaths::kCameraShotJpg;
constexpr const char* kShotBmp = sdpaths::kCameraShotBmp;
constexpr int kMaxPhotos = 4;  // per capsule, the cloud's limit
constexpr int kSide = ui::px(24);
constexpr int kInset = ui::px(6);
constexpr int kShutterRadius = ui::px(40);
// The view: the next frame as soon as the panel is free for it (a fast refresh
// takes ~0.5 s), and a pause (the camera off) after a minute without input.
constexpr uint32_t kLiveGapMs = 400;
constexpr uint32_t kLiveIdleMs = 60 * 1000;

bool hit(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

bool writeShot(const std::vector<uint8_t>& jpeg) {
  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("CAM", kShotJpg, out)) return false;
  const bool ok = out.write(jpeg.data(), jpeg.size()) == jpeg.size();
  out.close();
  return ok;
}

// The 1-bit preview, as large as fits the box.
bool makePreview(const camera::Shot& shot, const Rect& box) {
  if (!shot.width || !shot.height) return false;
  const float scale = std::min(static_cast<float>(box.width - 2 * kInset) / shot.width,
                               static_cast<float>(box.height - 2 * kInset) / shot.height);
  const int w = std::max(1, static_cast<int>(shot.width * scale));
  const int h = std::max(1, static_cast<int>(shot.height * scale));
  bobo::storage::File src;
  bobo::storage::File out;
  if (!bobo::storage::openFileForRead("CAM", kShotJpg, src) || !bobo::storage::openFileForWrite("CAM", kShotBmp, out)) return false;
  const bool ok = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(src, out, w, h);
  out.close();
  return ok;
}

bool drawPreview(const GfxRenderer& renderer, const Rect& box) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("CAM", kShotBmp, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok || bitmap.getWidth() <= 0 || bitmap.getHeight() <= 0) return false;
  const int w = std::min(bitmap.getWidth(), box.width - 2 * kInset);
  const int h = std::min(bitmap.getHeight(), box.height - 2 * kInset);
  return renderer.drawBitmap(bitmap, box.x + (box.width - w) / 2, box.y + (box.height - h) / 2, w, h);
}

void centered(const GfxRenderer& renderer, const int fontId, const int cx, const int y, const char* text) {
  renderer.drawText(fontId, cx - renderer.getTextWidth(fontId, text) / 2, y, text);
}

}  // namespace

void CapsulePhotoActivity::onEnter() {
  Activity::onEnter();
  ActivityResult cancelled;
  cancelled.isCancelled = true;
  setResult(std::move(cancelled));
  stage_ = Stage::Starting;  // loop() starts the camera once this frame is up
  requestUpdate();
}

void CapsulePhotoActivity::onExit() {
  camera::liveStop();
  if (!kept_) bobo::storage::remove(kShotJpg);
  bobo::storage::remove(kShotBmp);
  Activity::onExit();
}

Rect CapsulePhotoActivity::photoBox(const GfxRenderer& renderer) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int top = m.topPadding + m.headerHeight + ui::px(16);
  return Rect{kSide, top, w - 2 * kSide, (w - 2 * kSide) * 3 / 4};
}

Rect CapsulePhotoActivity::photoArea(const GfxRenderer& renderer) {
  const Rect box = photoBox(renderer);
  return Rect{box.x + kInset, box.y + kInset, box.width - 2 * kInset, box.height - 2 * kInset};
}

CapsulePhotoActivity::Layout CapsulePhotoActivity::layout() const {
  const int w = renderer.getScreenWidth();
  Layout l;
  l.box = photoBox(renderer);
  const int cy = l.box.y + l.box.height + ui::px(126);
  l.shutter = Rect{w / 2 - kShutterRadius, cy - kShutterRadius, 2 * kShutterRadius, 2 * kShutterRadius};
  const int cancelW = std::max(ui::px(104), chrome::pillWidth(renderer, UI_10_FONT_ID, tr(STR_CAM_CANCEL)));
  l.cancel = Rect{kSide + ui::px(8), cy - ui::px(22), cancelW, ui::px(44)};
  const int useW = std::max(ui::px(132), chrome::pillWidth(renderer, UI_10_FONT_ID, tr(STR_CAM_USE)));
  const int retakeW = std::max(ui::px(132), chrome::pillWidth(renderer, UI_10_FONT_ID, tr(STR_CAM_RETAKE)));
  l.use = Rect{w / 2 - ui::px(8) - useW, cy - ui::px(23), useW, ui::px(46)};
  l.retake = Rect{w / 2 + ui::px(8), cy - ui::px(23), retakeW, ui::px(46)};
  return l;
}

void CapsulePhotoActivity::startLive() {
  stage_ = Stage::Starting;
  failure_ = nullptr;
  shownSeq_ = 0;
  // On the panel before the USB port goes to the camera (no console meanwhile).
  requestUpdateAndWait();
  camera::Shot shot;
  const bool ok = camera::liveStart(&shot);
  LOG_INF("CAM", "live view %s: %ux%u", ok ? "on" : "failed", shot.width, shot.height);
  lastInputAt_ = bobo::time::millis();
  frameAt_ = 0;
  if (!ok) failure_ = tr(STR_CAM_FAILED);
  stage_ = ok ? Stage::Live : Stage::Failed;
  requestUpdate();
}

void CapsulePhotoActivity::pause() {
  stage_ = Stage::Paused;
  requestUpdate();
  camera::liveStop();  // ~2 s: the USB port back, the boost off
  LOG_INF("CAM", "live view paused");
}

void CapsulePhotoActivity::shoot() {
  // The picture on screen stays while the shot is taken and saved.
  stage_ = Stage::Capturing;
  failure_ = nullptr;
  requestUpdate();
  std::vector<uint8_t> jpeg;
  camera::Shot shot;
  bool ok = camera::liveShot(jpeg, &shot);
  camera::liveStop();
  ok = ok && writeShot(jpeg);
  std::vector<uint8_t>().swap(jpeg);
  preview_ = ok && makePreview(shot, layout().box);
  LOG_INF("CAM", "shot %s: %ux%u, preview %d", ok ? "ok" : "failed", shot.width, shot.height, preview_);
  if (!ok) failure_ = tr(STR_CAM_FAILED);
  stage_ = ok ? Stage::Review : Stage::Failed;
  requestUpdate();
}

void CapsulePhotoActivity::keep() {
  const bool folder = !dir_.empty();
  const char* dir = folder ? dir_.c_str() : voice::capsule::kDir;
  char path[96] = {};
  int number = 0;
  for (int i = 1; i <= kMaxPhotos && !path[0]; ++i) {
    char candidate[sizeof(path)];
    if (folder)
      snprintf(candidate, sizeof(candidate), "%s/%d.jpg", dir, i);
    else if (i == 1)
      snprintf(candidate, sizeof(candidate), "%s/%s.jpg", dir, name_.c_str());
    else
      snprintf(candidate, sizeof(candidate), "%s/%s-%d.jpg", dir, name_.c_str(), i);
    if (bobo::storage::exists(candidate)) continue;
    snprintf(path, sizeof(path), "%s", candidate);
    number = i;
  }
  if (!path[0] || !bobo::storage::ensureDirectoryExists(dir) || !bobo::storage::rename(kShotJpg, path)) {
    LOG_ERR("CAM", "photo not kept for %s", folder ? dir : name_.c_str());
    failure_ = tr(STR_CAM_SAVE_FAILED);
    stage_ = Stage::Failed;
    requestUpdate();
    return;
  }
  kept_ = true;
  LOG_INF("CAM", "photo kept: %s", path);
  if (folder) {
    // 瞬间 shows this preview as it is (the same frame).
    char preview[sizeof(path)];
    snprintf(preview, sizeof(preview), "%s/%d.bmp", dir, number);
    if (preview_) bobo::storage::rename(kShotBmp, preview);
  } else {
    voice::capsule::kick();
  }
  setResult(FilePathResult{path});
  finish();
}

void CapsulePhotoActivity::cancel() { finish(); }

void CapsulePhotoActivity::loop() {
  const Stage stage = stage_.load();
  if (stage == Stage::Capturing) return;
  if (stage == Stage::Starting) {
    startLive();
    return;
  }
  const bool back = mappedInput.wasReleased(Button::Back);
  const bool shutter = mappedInput.wasPressed(Button::Confirm);
  if (shutter) mappedInput.swallowRelease(Button::Confirm);
  int x = 0;
  int y = 0;
  const bool tapped = mappedInput.wasScreenTapped(x, y);
  if (back || shutter || tapped) lastInputAt_ = bobo::time::millis();
  if (back) {
    cancel();
    return;
  }
  const Layout l = layout();
  const bool onShutter = shutter || (tapped && (hit(l.shutter, x, y) || hit(l.box, x, y)));
  switch (stage) {
    case Stage::Review:
      if (tapped && hit(l.use, x, y))
        keep();
      else if (shutter || (tapped && hit(l.retake, x, y)))
        startLive();
      return;
    case Stage::Live:
      if (onShutter) {
        shoot();
      } else if (tapped && hit(l.cancel, x, y)) {
        cancel();
      } else if (bobo::time::millis() - lastInputAt_ >= kLiveIdleMs) {
        pause();
      } else if (camera::liveSeq() != shownSeq_.load() && bobo::time::millis() - frameAt_.load() >= kLiveGapMs) {
        requestUpdate();  // a newer frame, and the panel is free for it
      }
      return;
    default:  // Paused, Failed: the shutter (or a tap on the picture) starts the view again
      if (onShutter)
        startLive();
      else if (tapped && hit(l.cancel, x, y))
        cancel();
      return;
  }
}

void CapsulePhotoActivity::render(RenderLock&&) {
  const auto& m = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const Layout l = layout();
  const Stage stage = stage_.load();
  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, m.topPadding, w, m.headerHeight}, dir_.empty() ? tr(STR_CAM_TITLE) : tr(STR_MOMENT_APP),
                 nullptr, true);
  renderer.drawRoundedRect(l.box.x, l.box.y, l.box.width, l.box.height, 2, ui::px(10), true);
  const Rect area = photoArea(renderer);
  const int cx = l.box.x + l.box.width / 2;
  const int cy = l.box.y + l.box.height / 2;
  switch (stage) {
    case Stage::Starting:
      frame_.clear();
      camera::ui::drawGlyph(renderer, cx, cy - ui::px(28), 2.0f, true);
      centered(renderer, UI_10_FONT_ID, cx, cy + ui::px(24), tr(STR_CAM_STARTING));
      break;
    case Stage::Live: {
      uint32_t seq = shownSeq_.load();
      if (camera::liveFrame(frame_, seq)) shownSeq_ = seq;
      frameAt_ = bobo::time::millis();
      if (frame_.empty() || !camera::ui::drawJpeg(renderer, frame_.data(), frame_.size(), area))
        centered(renderer, UI_10_FONT_ID, cx, cy - ui::px(12), tr(STR_CAM_WAITING));
      break;
    }
    case Stage::Paused:
      camera::ui::drawGlyph(renderer, cx, cy - ui::px(28), 2.0f, true);
      centered(renderer, UI_10_FONT_ID, cx, cy + ui::px(24), tr(STR_CAM_PAUSED));
      break;
    case Stage::Capturing:
      if (frame_.empty() || !camera::ui::drawJpeg(renderer, frame_.data(), frame_.size(), area))
        centered(renderer, UI_10_FONT_ID, cx, cy - ui::px(12), tr(STR_CAM_CAPTURING));
      break;
    case Stage::Review:
      if (!preview_ || !drawPreview(renderer, l.box))
        centered(renderer, UI_10_FONT_ID, cx, cy - ui::px(12), tr(STR_CAM_NO_PREVIEW));
      break;
    case Stage::Failed:
      centered(renderer, UI_10_FONT_ID, cx, cy - ui::px(12), failure_ ? failure_ : tr(STR_CAM_FAILED));
      break;
  }
  if (stage == Stage::Review) {
    chrome::pill(renderer, l.use, UI_10_FONT_ID, tr(STR_CAM_USE), true);
    chrome::pill(renderer, l.retake, UI_10_FONT_ID, tr(STR_CAM_RETAKE), false);
  } else if (stage == Stage::Capturing) {
    centered(renderer, UI_10_FONT_ID, w / 2, l.shutter.y + l.shutter.height / 2 - ui::px(12), tr(STR_CAM_CAPTURING));
  } else {
    chrome::strokeCircle(renderer, l.shutter.x, l.shutter.y, l.shutter.width, 3);
    const int disc = l.shutter.width * 3 / 4;
    chrome::fillCircle(renderer, l.shutter.x + (l.shutter.width - disc) / 2, l.shutter.y + (l.shutter.width - disc) / 2,
                       disc);
    centered(renderer, SMALL_FONT_ID, w / 2, l.shutter.y + l.shutter.height + ui::px(10), tr(STR_CAM_SHOOT));
    chrome::pill(renderer, l.cancel, UI_10_FONT_ID, tr(STR_CAM_CANCEL), false);
  }
  centered(renderer, SMALL_FONT_ID, w / 2, l.shutter.y + l.shutter.height + ui::px(70),
           dir_.empty() ? tr(STR_CAM_GOES_INTO) : tr(STR_MOMENT_LOCAL));
  renderer.displayBuffer(stage == Stage::Review ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}
