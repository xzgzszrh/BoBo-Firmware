#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "moments/MomentStore.h"

// 瞬间, the photo app of camera units (moments/MomentStore.h): 拍一张 on top,
// then the moments, newest first, a page at a time (swipe up / down): the
// thumbnail, the time, the narration and photo count, and how far the send got.
// A new shot opens its moment at once, for the narration.
class MomentsActivity final : public Activity {
 public:
  MomentsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Moments", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct Layout {
    Rect shoot;
    int listTop;
    int rows;
    int pagesY;
  };
  Layout layout() const;
  int pageCount() const;
  void reload();
  void loadPage();
  void shoot();
  void open(const std::string& id);

  std::vector<std::string> ids_;
  std::vector<moments::Moment> rows_;
  int page_ = 0;
  int mark_ = 0;
};
