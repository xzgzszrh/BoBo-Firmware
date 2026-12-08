#pragma once

#include <cstdint>

#include "activities/Activity.h"
#include "debug/FontUsb.h"

// 从电脑导入字体: in front while the BoBo website imports a font family over the USB cable
// (debug/FontUsb, font.begin .. font.commit). Shows the family, the file being received and how far
// it is; Back cancels the import (its staged files are dropped). Closes itself when the session ends,
// returning to whatever was in front (the system-font gate and onboarding's font step then check the
// font again on their own).
class UsbFontImportActivity final : public Activity {
 public:
  UsbFontImportActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, uint32_t session)
      : Activity("UsbFontImport", renderer, mappedInput), session_(session) {}

  void onEnter() override;
  // Leaving while the session runs (a long Back goes Home) cancels it.
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }
  // The requests come back to back: no idle delay between loop passes.
  bool skipLoopDelay() override { return true; }
  bool suppressesGlobalInput() const override { return true; }
  bool handleHomeGesture() override { return true; }
  bool allowsArcMenu() const override { return false; }

 private:
  const uint32_t session_;
  fontusb::Progress shown_;
  uint32_t lastPaintMs_ = 0;
  bool firstFrame_ = true;
};
