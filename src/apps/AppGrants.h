#pragma once

#include <I18n.h>

#include <cstdint>
#include <string>
#include <vector>

#include "AppPermissions.h"

// The device side of app permissions (AppPermissions.h): the declared set read
// from the installed app.json, the user's switches in sdpaths::kAppPermsFile and
// the effective set every host call checks. Any task: the off table is guarded
// by a mutex and read from the card once.
namespace apps::perms {

// The known permissions the installed app's app.json declares (0 when it cannot be read).
uint32_t declared(const std::string& id);
// What the user switched off for the app (kept across updates, reinstalls and uninstalls).
uint32_t switchedOff(const std::string& id);
// declared & ~switchedOff: what the app may use right now.
uint32_t effectiveFor(const std::string& id);
// Switches one permission on or off for the app; persists. False when the card write failed.
bool setOn(const std::string& id, uint32_t bit, bool on);

// The UI line of a permission (安装确认、应用信息): "使用按键（不含电源键……）".
StrId label(uint32_t bit);
// The declared permissions of a manifest as UI lines: known names as label(), free text as is.
void describe(const Declared& declared, std::vector<std::string>& lines);

}  // namespace apps::perms
