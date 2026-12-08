#include "Onboarding.h"

#include <GfxRenderer.h>
#include <bobo/log.h>
#include <cstdint>
#include <Memory.h>
#include <bobo/kv_store.h>

#include <utility>

#include "MappedInputManager.h"
#include "OnboardingActivity.h"
#include "activities/ActivityManager.h"

// main.cpp's, like activityManager.
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace onboarding {
namespace {

// In NVS like the account token (BoBoCloud.cpp): it survives firmware updates
// and SD-card swaps.
constexpr const char* kNvsNamespace = "onboarding";
constexpr const char* kNvsDone = "done";
// The guide's version. A firmware whose guide shows something new raises it:
// every device that stored a lower one (0: none, a new device or an update from
// 2.3) gets the guide once at its next start, set up or not. 3: the v3 firmware
// (the AI key, capsules, apps as the AI's abilities, Wi-Fi and the account, the
// AI service).
constexpr uint8_t kGuideVersion = 3;
constexpr const char* kNvsVersion = "ver";

bool doneFlag() {
  bobo::storage::kv::Store prefs;
  // The namespace does not exist before the first markDone().
  if (!prefs.begin(kNvsNamespace, true)) return false;
  const bool done = prefs.getBool(kNvsDone, false);
  prefs.end();
  return done;
}

void open(const OnboardingActivity::Step first, const bool replay) {
  auto guide = makeUniqueNoThrow<OnboardingActivity>(renderer, mappedInputManager, first, replay);
  if (!guide) {
    LOG_ERR("GUIDE", "OOM: onboarding");
    if (!replay) activityManager.goHome();
    return;
  }
  if (replay)
    activityManager.pushActivity(std::move(guide));
  else
    activityManager.replaceActivity(std::move(guide));
}

}  // namespace

void markDone() {
  bobo::storage::kv::Store prefs;
  if (!prefs.begin(kNvsNamespace, false)) {
    LOG_ERR("GUIDE", "cannot save the done flag");
    return;
  }
  prefs.putBool(kNvsDone, true);
  prefs.putUChar(kNvsVersion, kGuideVersion);
  prefs.end();
}

int seenVersion() {
  bobo::storage::kv::Store prefs;
  // The namespace does not exist before the first markDone().
  if (!prefs.begin(kNvsNamespace, true)) return 0;
  const int version = prefs.getUChar(kNvsVersion, 0);
  prefs.end();
  return version;
}

bool needed() { return seenVersion() < kGuideVersion; }

void start() { open(OnboardingActivity::Step::Language, false); }

void replay() { open(OnboardingActivity::Step::Language, true); }

bool doneStored() { return doneFlag(); }

void clearDone() {
  bobo::storage::kv::Store prefs;
  if (!prefs.begin(kNvsNamespace, false)) return;
  prefs.remove(kNvsDone);
  prefs.remove(kNvsVersion);
  prefs.end();
}

}  // namespace onboarding
