#pragma once

#include <ArduinoJson.h>

#include <cstdint>

#include "InstallTask.h"

class GfxRenderer;

// install_app on the device (InstallTask.h): the check-in hands the task over; the main loop
// installs one app at a time on a worker through the store's install path (apps::install, the
// 我的应用 entry of the catalog), reports the outcome (bobocloud::reportTask), shows 已安装 /
// 应用没装上 on Home or a main tab (never over a book) and marks the app 新 in the store's 我的 tab
// until it is opened. Off on BoBoLite (BOBO_INSTALL_TASK 0): every call below is a no-op there
// and accept() answers Unsupported.
namespace apps::installtask {

enum class Accept : uint8_t {
  Taken,        // queued, or known already: reported once done
  Invalid,      // report it failed now (kInvalidResult)
  Unsupported,  // this firmware runs no installed apps: report "unsupported by this firmware"
};

#if BOBO_INSTALL_TASK
// The check-in, with netMutex held: parses and queues only (no SD, no network, no waiting).
Accept accept(JsonVariantConst task);
// Main loop, after the activity's loop (never during a USB drive session): applies a finished
// job, shows a waiting notice, saves the 新 marks, and starts the next install or report while
// the network is up.
void tick(GfxRenderer& renderer);
// The store's 我的 tab: installed by install_app and not opened since. No SD access; any task.
bool isNew(const char* id);
// The app was opened (AppLauncher): no longer 新.
void opened(const char* id);
#else
inline Accept accept(JsonVariantConst) { return Accept::Unsupported; }
inline void tick(GfxRenderer&) {}
inline bool isNew(const char*) { return false; }
inline void opened(const char*) {}
#endif

}  // namespace apps::installtask
