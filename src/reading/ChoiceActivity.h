#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/OptionPopup.h"

// A titled message with a few named choices (ConfirmationActivity with its
// own labels). The result is MenuResult{action = chosen index}; Back or a tap
// outside the dialog cancels.
class ChoiceActivity final : public Activity {
 public:
  ChoiceActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title, std::string message,
                 std::vector<std::string> options, int defaultIndex = 0);

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  std::string title_;
  std::string message_;
  std::vector<std::string> options_;
  void showPage(int selected);
  int page_ = 0;
  bool nextPage_ = false;
  int defaultIndex_ = 0;
  OptionPopup popup_;
};
