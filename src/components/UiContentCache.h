#pragma once

#include <GfxRenderer.h>
#include <HalMemory.h>

#include "CrossPointSettings.h"

// An immutable snapshot of root-tab content. Status/header are drawn afresh.
// PSRAM only: devices without it keep the normal single-framebuffer path.
class UiContentCache {
 public:
  void invalidate() { valid_ = false; }
  void release() {
    data_.reset();
    bytes_ = 0;
    valid_ = false;
  }
  bool restore(GfxRenderer& renderer, int top, uint64_t key) {
    if (!valid_ || key_ != key || top_ != top || width_ != renderer.getScreenWidth() ||
        height_ != renderer.getScreenHeight() - top || orientation_ != renderer.getOrientation() ||
        polarity_ != SETTINGS.screenInverted)
      return false;
    return renderer.copyBufferToRegion(0, top_, width_, height_, data_.get(), bytes_);
  }
  void save(GfxRenderer& renderer, int top, uint64_t key) {
    width_ = renderer.getScreenWidth();
    height_ = renderer.getScreenHeight() - top;
    top_ = top;
    const size_t bytes = renderer.getRegionByteSize(0, top, width_, height_);
    if (!data_ || bytes != bytes_) {
      data_ = HalMemory::allocatePsram(bytes);
      bytes_ = bytes;
    }
    if (!data_) {
      valid_ = false;
      return;
    }
    key_ = key;
    orientation_ = renderer.getOrientation();
    polarity_ = SETTINGS.screenInverted;
    valid_ = renderer.copyRegionToBuffer(0, top, width_, height_, data_.get(), bytes_);
  }

 private:
  HalMemory::PsramBuffer data_;
  uint64_t key_ = 0;
  size_t bytes_ = 0;
  int top_ = 0, width_ = 0, height_ = 0;
  GfxRenderer::Orientation orientation_ = GfxRenderer::Orientation::Portrait;
  uint8_t polarity_ = 0;
  bool valid_ = false;
};
