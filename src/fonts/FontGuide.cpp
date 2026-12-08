#include "FontGuide.h"

#include <Logging.h>
#include <bobo/kv_store.h>
#include <bobo/net_wifi.h>

#include <string>

#include "SdCardFontSystem.h"
#include "activities/onboarding/Onboarding.h"
#include "fonts/SystemFont.h"

namespace fontguide {
namespace {
constexpr const char* kNvs = "onboarding";  // next to the guide's own flags
constexpr const char* kKey = "fontTip";
int s_shown = -1;  // -1 not read yet

bool shown() {
  if (s_shown < 0) {
    bobo::storage::kv::Store prefs;
    s_shown = prefs.begin(kNvs, true) && prefs.getBool(kKey, false) ? 1 : 0;
    prefs.end();
  }
  return s_shown == 1;
}

// A family besides the firmware's built-in one and the system font (either edition).
bool hasExtraFamily() {
  for (const auto& family : sdFontSystem.registry().getFamilies()) {
    if (!family.builtin && !sysfont::isEditionFamily(family.name)) return true;
  }
  return false;
}
}  // namespace

bool due() {
  if (shown()) return false;
  if (!bobo::net::wifi::connected()) return false;
  if (onboarding::needed()) return false;
  if (hasExtraFamily()) {
    markShown();  // they found the library already
    return false;
  }
  return true;
}

void markShown() {
  if (shown()) return;
  bobo::storage::kv::Store prefs;
  if (prefs.begin(kNvs, false)) {
    prefs.putBool(kKey, true);
    prefs.end();
  }
  s_shown = 1;
  LOG_INF("FONT", "First-online font prompt done");
}

}  // namespace fontguide
