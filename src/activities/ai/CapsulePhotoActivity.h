#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"

// 给胶囊补一张照片 on camera units (camera/Camera.h).
// The camera's live view fills the frame (about one and a half
// pictures a second: the panel's pace); the AI key (or the shutter, or a tap on
// the picture) keeps the picture on screen, then 用这张 keeps it and 重拍 goes
// back to the view; Back leaves without one. The view pauses (the camera off)
// after a minute without input, a tap goes on; the camera is off while a photo
// is reviewed.
//
// `name` is the capsule queue name the photo goes under: a recording's file
// name without ".bcap" (CapsuleRecorder::savedName(); the photo goes up after
// that recording, with its upload id) or a capsule id from 胶囊仓 (the photo goes
// up as one of that capsule's). A kept photo is `<kDir>/<name>.jpg`, then
// `-2` ... `-4`; the result is a FilePathResult with it, or cancelled.
//
// 瞬间 (moments/MomentStore.h) uses the page with a Folder: the photo is kept as
// `<dir>/<n>.jpg` (n = 1 .. 4, the first free) with its preview as `<dir>/<n>.bmp`,
// and nothing goes to the upload queue.
class CapsulePhotoActivity final : public Activity {
 public:
  struct Folder {
    std::string dir;
  };

  CapsulePhotoActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string name)
      : Activity("CapsulePhoto", renderer, mappedInput), name_(std::move(name)) {}
  CapsulePhotoActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Folder folder)
      : Activity("CapsulePhoto", renderer, mappedInput), dir_(std::move(folder.dir)) {}

  // The photo's frame, and the part of it a preview fills (previews are made to
  // fit it). 瞬间's page shows its photos in the same frame.
  static Rect photoBox(const GfxRenderer& renderer);
  static Rect photoArea(const GfxRenderer& renderer);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // Awake while the camera is on or a photo waits for 用这张; a paused view may sleep.
  bool preventAutoSleep() override {
    const Stage stage = stage_.load();
    return stage != Stage::Paused && stage != Stage::Failed;
  }
  // The AI key is the shutter here, not the voice chat.
  bool suppressesGlobalInput() const override { return true; }

 private:
  // Starting: the camera powers up (loop() starts it once this frame is up).
  // Live: the view. Paused: the view stopped for want of input. Capturing: the
  // shot is taken and saved, its picture stays on screen. Review: 用这张 / 重拍.
  enum class Stage : uint8_t { Starting, Live, Paused, Capturing, Review, Failed };
  struct Layout {
    Rect box, shutter, cancel, use, retake;
  };
  Layout layout() const;
  void startLive();
  void pause();
  void shoot();
  void keep();
  void cancel();

  const std::string name_;
  const std::string dir_;  // a Folder's, else empty
  std::atomic<Stage> stage_{Stage::Starting};
  bool preview_ = false;  // the review shows the picture (else a line of text)
  bool kept_ = false;
  const char* failure_ = nullptr;
  uint32_t lastInputAt_ = 0;           // the view pauses kLiveIdleMs after it
  std::atomic<uint32_t> frameAt_{0};   // millis() of the last render of the view
  std::atomic<uint32_t> shownSeq_{0};  // camera::liveSeq() of the frame on screen
  std::vector<uint8_t> frame_;         // that frame (render's; kept while capturing)
};
