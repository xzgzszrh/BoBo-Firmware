#pragma once

#include <SdPaths.h>

#include <cstdint>
#include <string>
#include <vector>

// Apps shown on the 应用 tab (docs/apps-platform.md): firmware built-ins and
// apps installed under sdpaths::kAppsDir/<id>/.
namespace apps {

constexpr const char* kAppsRoot = sdpaths::kAppsDir;
// Folders copied here are installed when the launcher next scans.
constexpr const char* kSideloadRoot = sdpaths::kSideloadDir;
// Manifest schema and ELF host API level this firmware implements
// (app-sdk/include/bobo_app.h, app-sdk/host_symbols.json). API 7 (2.6):
// light apps (轻应用, "runtime": "lua", app-sdk/docs/API7.md) and the ELF
// additions bobo_has_capability / bobo_random_seed / bobo_locale. API 8
// (app-sdk/docs/API8.md): permissions
// checked on install and by the host, key claims, reading engines, reading
// time and home-page books. Every API 1..7 app keeps working unchanged.
constexpr int kApiLevel = 8;
// The source marker (sdpaths::kAppSourceFile) of an app installed from the
// store's 我的应用: the bound account's own upload, maybe not reviewed. Not a
// local install: a store install of the same id replaces it, marker and all.
constexpr const char* kSourceMine = "mine";

enum class Builtin : uint8_t {
  None,
  WeRead,
  Store,
  Assistant,
  Transfer,
  Journal,
  Memory,
  Capsules,
  Pomodoro,
  BoBoRead,
  Weather,
  Huabao,
  Moments,  // camera units only (Registry::scan)
  ReadingStats
};

struct AppInfo {
  std::string id;  // folder name; built-ins use a fixed id
  std::string name;
  std::string nameEn;
  std::string nameZhHant;  // app.json "name_zh_hant" (API 7), shown in Traditional Chinese
  std::string version;
  std::string description;
  Builtin builtin = Builtin::None;
  bool hasElf = false;
  bool hasMcp = false;
  bool hasUi = false;  // ui.json: screens driven by its cloud tools
  // 轻应用 (light app): "runtime": "lua" with main.lua, runs in LuaAppActivity on
  // every board. Every other installed app is an 应用 (native: ELF per chip,
  // or ui.json / mcp tools).
  bool hasLua = false;
  bool hasSettings = false;
  bool hasIcon = false;
  // Installed from 导入, a side-load or the dev protocol (sdpaths::kAppSourceFile),
  // not from the store: the launcher and 应用信息 say 本地导入.
  bool localInstall = false;
  // Installed from the store's 我的应用 (marker kSourceMine): the launcher and
  // 应用信息 say 我的应用. Never set together with localInstall.
  bool mineInstall = false;
  int api = 1;              // app.json "api"
  uint32_t permissions = 0;  // the known permissions app.json declares (apps::perms bits)
  // API 8 reading engine (app.json "reader"): the book formats it opens and its name in 设置.
  std::vector<std::string> readerFormats;
  std::string readerName;

  bool installed() const { return builtin == Builtin::None || builtin == Builtin::WeRead; }
  bool runnable() const { return hasLua || hasElf; }
  bool light() const { return hasLua; }
  // Launcher label in the UI language.
  const char* label() const;
};

// What the store and 应用信息 say about a built-in (an entry in kBuiltinAbout,
// AppRegistry.cpp, keyed by id): a description and up to kMaxBuiltinFeatures
// short lines in the UI language, and its store category slug (see
// apps::categoryLabel). Empty for installed apps and built-ins without an entry.
inline constexpr int kMaxBuiltinFeatures = 4;
struct BuiltinAbout {
  const char* description = "";
  const char* features[kMaxBuiltinFeatures] = {};
  int featureCount = 0;
  const char* category = "";
};
BuiltinAbout builtinAbout(const std::string& id);

// A destructive integration can supply a more specific confirmation than its label.
const char* uninstallPrompt(const std::string& id, const char* label);
bool validId(const char* id);
std::string appDir(const std::string& id);
std::string appFile(const std::string& id, const char* file);
// Reads one installed manifest by slug, without scanning or touching the UI registry.
bool readInstalled(const std::string& id, AppInfo& app);
// Puts a fully written folder `staging` (on the card, outside the app's own
// folder) in place as app `id`: the installed copy's state.json and user/
// move into it, then it replaces the installed folder. Store installs, 导入
// and the dev protocol all end here. `origin` ("import", "sideload", "dev")
// marks a local install (sdpaths::kAppSourceFile), kSourceMine a 我的应用
// install; nullptr = from the store.
// The caller invalidates the registry (on the UI task).
// A detached store worker can outlive the UI. Capture this at the install request, so a
// subsequent confirmed uninstall wins even when a staged download finishes much later.
uint32_t readerInstallGeneration();
bool installStaged(const std::string& id, const std::string& staging, const char* origin, std::string& why,
                   uint32_t generation = readerInstallGeneration());

// Reads the installed apps' manifests from the SD card without touching the
// Registry (whose list belongs to the UI task) or importing side-loaded
// folders, so any task may call it (mcp::Service does).
std::vector<AppInfo> scanInstalled();

class Registry {
 public:
  // Built-ins first, then installed apps in folder order. Scans the SD card
  // on first use and after invalidate().
  const std::vector<AppInfo>& list();
  const AppInfo* find(const std::string& id);
  void invalidate();
  // Deletes an installed app's folder, state included.
  bool uninstall(const std::string& id);

 private:
  void scan();
  std::vector<AppInfo> apps_;
  bool scanned_ = false;
  std::string fingerprint_;  // installed ids and versions at the last scan
};

Registry& registry();

}  // namespace apps
