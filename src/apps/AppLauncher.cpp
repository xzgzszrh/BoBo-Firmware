#include "AppLauncher.h"

#include <Memory.h>

#include "AppRegistry.h"
#include "WeReadInstall.h"
#include "InstallTaskRunner.h"
#include "RecentApps.h"
#include "SilentRestart.h"
#include "activities/ai/AiSettingsActivity.h"
#include "activities/apps/AppDetailActivity.h"
#include "activities/apps/AppStoreActivity.h"
#include "activities/apps/CloudAppActivity.h"
#include "activities/apps/ElfAppActivity.h"
#include "activities/apps/LuaAppActivity.h"
#include "activities/apps/HuabaoActivity.h"
#include "activities/apps/PomodoroActivity.h"
#include "activities/apps/ReadingStatsActivity.h"
#include "activities/apps/WeatherActivity.h"
#include "activities/boboread/BoBoReadActivity.h"
#include "activities/moments/MomentsActivity.h"
#include "activities/planner/CapsuleVaultActivity.h"
#include "activities/planner/JournalActivity.h"
#include "activities/planner/MemoryActivity.h"
#include "activities/weread/WeReadSession.h"
#include "activities/weread/WeReadShelfActivity.h"

namespace apps {

std::unique_ptr<Activity> makeAppActivity(const AppInfo& app, GfxRenderer& renderer, MappedInputManager& mappedInput) {
  // Every launch passes here (the 应用 tab, the Today page), 传输 included.
  if (app.builtin == Builtin::WeRead && !weread::installed()) return nullptr;
  recent::touch(app.builtin == Builtin::WeRead ? "weread" : app.id.c_str());
  // Opened: no longer 新 in the store's 我的 tab (installed by install_app).
  if (app.installed()) installtask::opened(app.id.c_str());
  switch (app.builtin) {
    case Builtin::WeRead:
      // A fragmented heap would starve the app's downloads: reopen it on a fresh one.
      if (WeReadSession::needsFreshHeap()) silentRestartToWeRead();
      return makeUniqueNoThrow<WeReadShelfActivity>(renderer, mappedInput);
    case Builtin::BoBoRead:
      return makeUniqueNoThrow<BoBoReadActivity>(renderer, mappedInput);
    case Builtin::Store:
      return makeUniqueNoThrow<AppStoreActivity>(renderer, mappedInput);
    case Builtin::Assistant:
      return makeUniqueNoThrow<AiSettingsActivity>(renderer, mappedInput);
    case Builtin::Transfer:
      // Replaces the whole stack: Wi-Fi and the web server need the heap.
      activityManager.goToFileTransfer();
      return nullptr;
    case Builtin::Journal:
      return makeUniqueNoThrow<JournalActivity>(renderer, mappedInput);
    case Builtin::Memory:
      return makeUniqueNoThrow<MemoryActivity>(renderer, mappedInput);
    case Builtin::Capsules:
      return makeUniqueNoThrow<CapsuleVaultActivity>(renderer, mappedInput);
    case Builtin::Pomodoro:
      return makeUniqueNoThrow<PomodoroActivity>(renderer, mappedInput);
    case Builtin::Weather:
      return makeUniqueNoThrow<WeatherActivity>(renderer, mappedInput);
    case Builtin::Huabao:
      return makeUniqueNoThrow<HuabaoActivity>(renderer, mappedInput);
    case Builtin::Moments:
      return makeUniqueNoThrow<MomentsActivity>(renderer, mappedInput);
    case Builtin::ReadingStats:
      return makeUniqueNoThrow<ReadingStatsActivity>(renderer, mappedInput);
    case Builtin::None:
      break;
  }
  // 轻应用 (Lua, every board) before 应用 (native ELF for this chip).
  if (app.hasLua) return makeUniqueNoThrow<LuaAppActivity>(renderer, mappedInput, app.id);
  if (app.hasElf) return makeUniqueNoThrow<ElfAppActivity>(renderer, mappedInput, app.id);
  // Tools in BoBo Cloud: the app's ui.json screens, else a panel of its tools.
  if (app.hasUi || app.hasMcp) return makeUniqueNoThrow<CloudAppActivity>(renderer, mappedInput, app.id);
  return makeUniqueNoThrow<AppDetailActivity>(renderer, mappedInput, app.id);
}

std::unique_ptr<Activity> makeAppActivity(const AppInfo& app, GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          LaunchContext launch) {
  if (!app.installed() || !app.runnable()) return nullptr;
  recent::touch(app.id.c_str());
  if (app.hasLua) return makeUniqueNoThrow<LuaAppActivity>(renderer, mappedInput, app.id, std::move(launch));
  return makeUniqueNoThrow<ElfAppActivity>(renderer, mappedInput, app.id, std::move(launch));
}

}  // namespace apps
