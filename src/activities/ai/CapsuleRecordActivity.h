#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "activities/Activity.h"
#include "ai/CapsuleRecorder.h"

// 闪念胶囊 recording, pushed by ActivityManager once the AI key (Confirm) is
// held. A black bubble grows out of the key's edge over the screen underneath
// while the key stays down, and a long buzz says the microphone is live;
// releasing the key saves the recording (a short buzz) or explains in one popup
// why nothing was saved. On camera units (camera/Camera.h) a saved recording
// leaves a camera in a ring where the bubble was: the ring fills over 5 s; the
// AI key (or a tap on it) opens CapsulePhotoActivity for a photo to go with the
// recording, a tap elsewhere or the time closes the page.
// Started on a capsule's page (Activity::capsuleRef()) the recording adds to that
// capsule: once saved, one popup says so (已追加到这条胶囊) instead of the photo prompt.
class CapsuleRecordActivity final : public Activity {
 public:
  // latched: started without a held key (the arc quick menu's capsule) - it records until
  // a tap, a key or the time limit instead of until the key is let go. capsule: the capsule on screen
  // (Activity::capsuleRef(), voice::capsule::isCapsuleRef), nullptr for a new capsule.
  CapsuleRecordActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, int64_t startedAtUnixMs,
                        bool latched = false, const char* capsule = nullptr, const char* capsuleTitle = nullptr)
      : Activity("CapsuleRecord", renderer, mappedInput), startedAtUnixMs_(startedAtUnixMs), latched_(latched) {
    if (!voice::capsule::isCapsuleRef(capsule)) return;
    snprintf(ref_, sizeof(ref_), "%s", capsule);
    if (capsuleTitle) refTitle_ = capsuleTitle;
  }
  // CAM:PROMPT (a test): straight to the photo prompt for the saved recording `photoName`.
  CapsuleRecordActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string photoName)
      : Activity("CapsuleRecord", renderer, mappedInput), startedAtUnixMs_(0), photoName_(std::move(photoName)) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return stage_ == Stage::Recording || stage_ == Stage::Saving; }
  bool handleHomeGesture() override;
  bool suppressesGlobalInput() const override { return true; }

 private:
  enum class Stage : uint8_t { Recording, Saving, PhotoPrompt, Photo, Notice, Closed };
  void showNotice(const char* text);
  void close();
  bool offerPhoto();
  void openPhoto();
  void renderPhotoPrompt();
  void renderAppendLabel();

  const int64_t startedAtUnixMs_;
  const bool latched_ = false;
  // The capsule the recording adds to ("" for a new capsule).
  char ref_[voice::capsule::kRefLen + 1] = {};
  std::string refTitle_;  // what the page called it (追加到：<refTitle_>)
  Stage stage_ = Stage::Recording;
  uint32_t enteredAt_ = 0;
  uint32_t stageAt_ = 0;
  // Hold time the bubble is drawn for, a multiple of the refresh period.
  uint32_t bubbleMs_ = 0;
  bool readyBuzzed_ = false;
  const char* notice_ = nullptr;
  // The saved recording the photo goes with, and the prompt's second (0..4).
  std::string photoName_;
  uint32_t promptStep_ = 0;
};
