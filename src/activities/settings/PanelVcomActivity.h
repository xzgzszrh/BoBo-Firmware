#pragma once
#include <BoardConfig.h>

#if FREEINK_DEVICE_METALIO_EINK4PLUS
#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"

// 设置 › 显示 › 黑色深度 (4.7" only): the vendor firmware's user VCOM setting
// (Metalio-E-INK4-Plus main/display/README.md "黑色深度"). Five levels 1.2-1.6 V
// in 0.1 V steps (util/BlackDepthLevels.h), saved at once and kept across restarts
// (util/PanelBlackDepth.h), a warning above the default, a way back to the default,
// and an A/B page-turn comparison. Existing settings styles only.
class PanelVcomActivity final : public Activity {
 public:
  PanelVcomActivity(GfxRenderer& r, MappedInputManager& in) : Activity("PanelVcom", r, in) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Action { Depth0, Depth1, Depth2, Depth3, Depth4, Reset, Test, Count };
  void choose(uint8_t depth);
  int page_ = 0;  // 0 the setting, 1/2 the comparison pages A/B
  bool unavailable_ = false;
  bool fullNext_ = false;
  Rect buttons_[Count];
};
#endif
