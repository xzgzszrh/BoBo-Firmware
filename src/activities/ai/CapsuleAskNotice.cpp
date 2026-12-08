#include "CapsuleAskNotice.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <bobo/time.h>

#include <cstdint>

#include "activities/Activity.h"  // ActivityManager needs Activity complete
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "agent/Secretary.h"
#include "components/UITheme.h"

namespace capsuleask {
namespace {
constexpr uint32_t kShowMs = 2500;
constexpr uint32_t kCheckMs = 1000;
bool waiting = false;    // a new question not announced yet
uint32_t shownAt = 0;    // the popup is up since (0: not up)
uint32_t checkedAt = 0;
}  // namespace

bool tick(GfxRenderer& renderer) {
  const uint32_t now = bobo::time::millis();
  if (shownAt) {
    if (now - shownAt < kShowMs) return true;
    shownAt = 0;
    activityManager.requestUpdate();  // repaint the page under the popup
    return false;
  }
  if (now - checkedAt < kCheckMs) return false;
  checkedAt = now;
  if (agent::secretary::takeNewQuestions() > 0) waiting = true;
  if (!waiting || !activityManager.canShowSystemPrompt()) return false;
  waiting = false;
  {
    RenderLock lock;
    GUI.drawPopup(renderer, tr(STR_TODAY_ASK_TITLE));
  }
  shownAt = now ? now : 1;
  return true;
}

}  // namespace capsuleask
