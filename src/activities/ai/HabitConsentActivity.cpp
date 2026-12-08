#include "HabitConsentActivity.h"

#include <I18n.h>

#include "HalDisplay.h"
#include "components/UITheme.h"

void HabitConsentActivity::onEnter() {
  Activity::onEnter();
  const char* options[] = {tr(STR_AI_HABIT_NOT_NOW), tr(STR_AI_HABIT_ALLOW)};
  popup_.showMessage(tr(STR_AI_HABIT_ASK_TITLE), tr(STR_AI_HABIT_ASK_BODY), options, 2, 1, [this](int index) {
    MenuResult choice;
    choice.action = index == 1 ? 1 : 0;
    setResult(ActivityResult(choice));
    finish();
  });
  requestUpdate(true);
}

void HabitConsentActivity::render(RenderLock&&) {
  renderer.clearScreen();
  if (popup_.processRender(renderer, mappedInput)) return;
  renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
}

void HabitConsentActivity::loop() {
  if (popup_.handleInput(mappedInput, [this] { requestUpdate(); })) return;
  // Dismissed without an answer (Back, a tap outside).
  ActivityResult res;
  res.isCancelled = true;
  setResult(std::move(res));
  finish();
}
