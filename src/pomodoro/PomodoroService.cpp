#include "PomodoroService.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <HalHaptics.h>
#include <I18n.h>

#include "Pomodoro.h"
#include "activities/Activity.h"  // ActivityManager needs Activity complete
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include <bobo/time.h>
namespace pomodoro {
namespace {
constexpr uint32_t kToastMs = 3000;
bool toastShown = false;
uint32_t toastAt = 0;
}  // namespace

bool service(GfxRenderer& renderer) {
  if (toastShown && bobo::time::millis() - toastAt >= kToastMs) {
    // Repaint the screen under the toast.
    toastShown = false;
    activityManager.requestUpdate();
  }
  bool late = false;
  const Event event = tick(&late);
  if (event == Event::None) return false;
  // Ended while the device slept: counted, nothing to announce.
  if (late) return false;
  HalHaptics::alert(settings().haptic);
  if (!activityManager.isHomeVisible() && activityManager.canShowSystemPrompt()) {
    RenderLock lock;
    GUI.drawPopup(renderer,
                  event == Event::FocusEnded ? tr(STR_POMO_TOAST_FOCUS_DONE) : tr(STR_POMO_TOAST_BREAK_DONE));
    toastShown = true;
    toastAt = bobo::time::millis();
  }
  return true;
}

}  // namespace pomodoro
