#pragma once

#include <cstdint>

#include "activities/Activity.h"

// 设置 › 按键与手势 › 快捷菜单:
// 惯用手 right / left and a picture of where and how the thumb arc opens the quick menu.
// Every number in the picture and the text that the recognizer also uses comes from arcmenu::kSwipe (start zone,
// direction windows); the small menu is the menu's own layout and raster, scaled; 团子 comes from PetArt only.
// The top bar is the BoBo flat one (BoBoDetailUi: back arrow optically on the margin, centred title, no rule), as
// in the mockup. A switch saves arcMenuHand at once and redraws the part below the top bar with the fast waveform. Nothing is
// allocated beyond the activity itself (freed on exit).
class ArcMenuSettingsActivity final : public Activity {
 public:
  ArcMenuSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ArcMenuSettings", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct Box {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
  };
  void choose(int hand);
  void drawBody(int top) const;          // caption, chips, picture, text (below the top bar)
  void drawPicture(int fx, int fy, int fw, int fh, bool left) const;

  mutable Box chips_[2];                 // tap areas of 右手 / 左手 (set by drawBody)
  Box back_;                             // tap area of the top bar's back arrow (set by render)
  bool drawn_ = false;                   // the status strip and the top bar are on the glass
  uint32_t changedAt_ = 0;               // a switch: its input time, for the redraw log line
};
