#pragma once

#include "activities/Activity.h"
#include "components/OptionPopup.h"

// A2: the one-time question before the first BoBo chat opened by the AI key
// (2.6; with BOBO_PET_HOME: from the pet page): may BoBo use the reading habits
// (agent::Purpose::ReadingHabits)? Never in Xiaozhi mode.
// Existing dialog style (OptionPopup), placeholder visuals until a final
// design exists. Result: MenuResult::action 1 = allow, 0 = not now; cancelled =
// dismissed (Back, a tap outside).
class HabitConsentActivity final : public Activity {
 public:
  HabitConsentActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("HabitConsent", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  OptionPopup popup_;
};
