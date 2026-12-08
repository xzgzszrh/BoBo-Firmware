#pragma once

#include "activities/Activity.h"
#include "components/LanguagePickerUi.h"

class MappedInputManager;

// 设置 › 语言: the guide's language card (components/LanguagePickerUi) under the
// page's header. A tap on a language switches the interface at once and returns
// to the settings; Up/Down switch it in place (button boards), Confirm or Back
// return.
class LanguageSelectActivity final : public Activity {
 public:
  LanguageSelectActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("LanguageSelect", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  // Switches the interface to row `index` and saves it.
  void choose(int index);

  // The rows on screen (render writes them under the render lock, loop reads them).
  Rect rows_[langui::kCount];
};
