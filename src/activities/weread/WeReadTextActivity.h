#pragma once
#include <vector>

#include "activities/Activity.h"
class WeReadTextActivity final : public Activity {
 public:
  WeReadTextActivity(GfxRenderer& r, MappedInputManager& i, std::string title, std::string text)
      : Activity("WeReadText", r, i), title_(std::move(title)), text_(std::move(text)) {}
  void onEnter() override {
    Activity::onEnter();
    requestUpdate();
  }
  void loop() override;
  void render(RenderLock&&) override;
  bool buffersInputDuringRender() const override { return true; }
  bool canBatchBufferedInput() const override { return true; }

 private:
  std::string title_, text_;
  std::vector<std::string> lines_;
  int page_ = 0, rows_ = 1, width_ = 0;
};
