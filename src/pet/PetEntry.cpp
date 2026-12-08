#include "PetEntry.h"

#include "PetHome.h"
#if BOBO_PET_HOME  // the pet page's only way in (ActivityManager, GO_PET); 2.6: none

#include <bobo/log.h>
#include <utility>
#include <Memory.h>

#include "activities/pet/PetActivity.h"

namespace pet {
bool openPage(GfxRenderer& renderer, MappedInputManager& input) {
  auto page = makeUniqueNoThrow<PetActivity>(renderer, input);
  if (!page) {
    LOG_ERR("PET", "OOM opening pet");
    return false;
  }
  activityManager.pushActivity(std::move(page));
  return true;
}
}  // namespace pet

#endif  // BOBO_PET_HOME
