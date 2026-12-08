#pragma once

#include <memory>
#include <string>

#include "AppServices.h"

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace apps {

struct AppInfo;

// The screen that opens `app`: a built-in's activity, the ELF host for apps
// with app.elf, the cloud app UI for apps with ui.json or mcp.json (their tools
// run in BoBo Cloud), otherwise the app page generated from app.json.
std::unique_ptr<Activity> makeAppActivity(const AppInfo& app, GfxRenderer& renderer, MappedInputManager& mappedInput);
// API 8: an ELF / Lua app opened with a book (reading engine) or from its home entry. nullptr when
// the app cannot take it (not runnable here).
std::unique_ptr<Activity> makeAppActivity(const AppInfo& app, GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          LaunchContext launch);

}  // namespace apps
