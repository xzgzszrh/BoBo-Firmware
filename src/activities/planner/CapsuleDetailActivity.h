#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"

// One 胶囊仓 capsule on camera units (camera/Camera.h):
// its text, when it came and what BoBo made of it, how many
// photos it has, and 补一张照片, which opens CapsulePhotoActivity for a photo the
// capsule queue then uploads as one of this capsule's. Units without a camera
// open the plain PlannerTextActivity instead. A capsule recording started here
// (长按胶囊键) adds to this capsule (capsuleRef()).
class CapsuleDetailActivity final : public Activity {
 public:
  CapsuleDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title, std::string text,
                        std::string meta, std::string capsuleId, int photos)
      : Activity("CapsuleDetail", renderer, mappedInput),
        title_(std::move(title)),
        text_(std::move(text)),
        meta_(std::move(meta)),
        capsuleId_(std::move(capsuleId)),
        photos_(photos) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
  const char* capsuleRef() const override { return capsuleId_.c_str(); }
  const char* capsuleTitle() const override { return text_.c_str(); }

 private:
  Rect addRect() const;

  const std::string title_, text_, meta_, capsuleId_;
  int photos_;
  bool added_ = false;  // a photo is waiting in the queue for this capsule
};
