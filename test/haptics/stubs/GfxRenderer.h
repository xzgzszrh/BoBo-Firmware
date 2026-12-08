#pragma once
class GfxRenderer {
 public:
  enum Orientation { Portrait, LandscapeClockwise, PortraitInverted, LandscapeCounterClockwise };
  Orientation getOrientation() const { return Portrait; }
  int getScreenWidth() const { return 480; }
  int getScreenHeight() const { return 800; }
  void tapToLogical(float nx, float ny, int& x, int& y) const {
    x = int(nx);
    y = int(ny);
  }
};
