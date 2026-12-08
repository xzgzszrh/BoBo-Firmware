#pragma once
#include <string>

#include "activities/Activity.h"

class Bitmap;
#include <bobo/storage_fwd.h>
namespace poster {
struct SleepPlan;
}

class SleepActivity final : public Activity {
 public:
  explicit SleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool fromTimeout = false)
      : Activity("Sleep", renderer, mappedInput), fromTimeout(fromTimeout) {}
  void onEnter() override;
  static void drawBoBoWallpaper(GfxRenderer& renderer, bool advance);

 private:
  void renderDefaultSleepScreen() const;
  void renderCustomSleepScreen() const;
  void renderCoverSleepScreen() const;
  // overlay: drawn over the image in every pass (black/white and both gray planes).
  // fill: a 画报, always filling the screen (poster::fillPlacement) instead of the cover-mode placement.
  void renderBitmapSleepScreen(const Bitmap& bitmap, bool preserveBackground = false,
                               void (*overlay)(GfxRenderer&) = nullptr, bool fill = false) const;
  // 画报's plan: an app's own face or a poster. False: the setting's screen draws instead.
  bool renderPlannedSleepScreen(const poster::SleepPlan& plan) const;
  bool renderSleepOverlayFile(bobo::storage::File& file, const char* pathForLog) const;
  bool renderTransparentOverlayPng(const std::string& path) const;
  bool renderSleepOverlayPath(const std::string& path) const;
  void renderLastScreenSleepScreen() const;
  void renderTransparentCustomSleepScreen() const;
  void renderBlankSleepScreen() const;
  void renderTodaySleepScreen() const;

  bool fromTimeout = false;
};
