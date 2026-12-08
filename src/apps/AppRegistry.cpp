#include "AppRegistry.h"
#include "WeReadInstall.h"

#include "AppFolderSwap.h"

#include <ArduinoJson.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

#include "AppEngines.h"
#include "AppPermissions.h"
#include "ReaderEngines.h"
#include "RecentBooksStore.h"
#include "camera/Camera.h"
#include "mcp/McpService.h"
#include "util/PsramJson.h"

namespace apps {
namespace {

constexpr size_t kManifestCap = 8 * 1024;
constexpr size_t kMaxInstalled = 32;
std::mutex readerMutation;
std::atomic<uint32_t> readerGeneration{0};

struct BuiltinDef {
  const char* id;
  Builtin kind;
};
constexpr BuiltinDef kBuiltins[] = {
    {"boboread", Builtin::BoBoRead}, {"journal", Builtin::Journal},
    {"memory", Builtin::Memory},
    {"capsules", Builtin::Capsules},   {"pomodoro", Builtin::Pomodoro}, {"weather", Builtin::Weather},
    {"huabao", Builtin::Huabao},       {"moments", Builtin::Moments},   {"readingstats", Builtin::ReadingStats},

    {"assistant", Builtin::Assistant}, {"transfer", Builtin::Transfer}, {"store", Builtin::Store},
};

// Store and 应用信息 texts of the built-ins (see BuiltinAbout). A new built-in
// only needs a line here; ids without a built-in yet are simply never asked for.
struct BuiltinAboutDef {
  const char* id;
  StrId description;
  const char* category;
  uint8_t featureCount;
  StrId features[kMaxBuiltinFeatures];
};
constexpr BuiltinAboutDef kBuiltinAbout[] = {
    {"boboread",
     StrId::STR_STORE3_DESC_BOBOREAD,
     "reading",
     3,
     {StrId::STR_STORE3_FEAT_BOBOREAD_1, StrId::STR_STORE3_FEAT_BOBOREAD_2, StrId::STR_STORE3_FEAT_BOBOREAD_3}},
    {"journal",
     StrId::STR_STORE3_DESC_JOURNAL,
     "efficiency",
     3,
     {StrId::STR_STORE3_FEAT_JOURNAL_1, StrId::STR_STORE3_FEAT_JOURNAL_2, StrId::STR_STORE3_FEAT_JOURNAL_3}},
    {"memory",
     StrId::STR_STORE3_DESC_MEMORY,
     "efficiency",
     3,
     {StrId::STR_STORE3_FEAT_MEMORY_1, StrId::STR_STORE3_FEAT_MEMORY_2, StrId::STR_STORE3_FEAT_MEMORY_3}},
    {"capsules",
     StrId::STR_STORE3_DESC_CAPSULES,
     "efficiency",
     3,
     {StrId::STR_STORE3_FEAT_CAPSULES_1, StrId::STR_STORE3_FEAT_CAPSULES_2, StrId::STR_STORE3_FEAT_CAPSULES_3}},
    {"pomodoro",
     StrId::STR_POMO_APP_DESC,
     "efficiency",
     3,
     {StrId::STR_STORE3_FEAT_POMODORO_1, StrId::STR_STORE3_FEAT_POMODORO_2, StrId::STR_STORE3_FEAT_POMODORO_3}},
    {"weather",
     StrId::STR_STORE3_DESC_WEATHER,
     "lifestyle",
     2,
     {StrId::STR_STORE3_FEAT_WEATHER_1, StrId::STR_STORE3_FEAT_WEATHER_2}},
    {"readingstats",
     StrId::STR_RSTAT_APP_DESC,
     "reading",
     3,
     {StrId::STR_RSTAT_FEAT_1, StrId::STR_RSTAT_FEAT_2, StrId::STR_RSTAT_FEAT_3}},
    {"huabao",
     StrId::STR_POSTER_STORE_DESC,
     "lifestyle",
     3,
     {StrId::STR_POSTER_STORE_FEAT_1, StrId::STR_POSTER_STORE_FEAT_2, StrId::STR_POSTER_STORE_FEAT_3}},
    {"moments",
     StrId::STR_MOMENT_STORE_DESC,
     "lifestyle",
     3,
     {StrId::STR_MOMENT_FEAT_1, StrId::STR_MOMENT_FEAT_2, StrId::STR_MOMENT_FEAT_3}},
    {"assistant",
     StrId::STR_STORE3_DESC_ASSISTANT,
     "tools",
     3,
     {StrId::STR_STORE3_FEAT_ASSISTANT_1, StrId::STR_STORE3_FEAT_ASSISTANT_2, StrId::STR_STORE3_FEAT_ASSISTANT_3}},
    {"transfer",
     StrId::STR_STORE3_DESC_TRANSFER,
     "tools",
     3,
     {StrId::STR_STORE3_FEAT_TRANSFER_1, StrId::STR_STORE3_FEAT_TRANSFER_2, StrId::STR_STORE3_FEAT_TRANSFER_3}},
    {"store",
     StrId::STR_STORE3_DESC_STORE,
     "tools",
     3,
     {StrId::STR_STORE3_FEAT_STORE_1, StrId::STR_STORE3_FEAT_STORE_2, StrId::STR_STORE3_FEAT_STORE_3}},
};

// Ids no package may take: the built-ins, and system apps that have no
// launcher entry yet (便笺 is `notes`, 2.6-PROGRAM S3).
constexpr const char* kReservedIds[] = {"notes", "weread"};

bool reservedId(const char* id) {
  for (const auto& b : kBuiltins)
    if (!strcmp(b.id, id)) return true;
  for (const char* r : kReservedIds)
    if (!strcmp(r, id)) return true;
  return false;
}

bool readManifest(const std::string& id, AppInfo& app) {
  std::string text;
  if (!bobo::storage::readFileToString("APPS", appFile(id, "app.json"), kManifestCap, text)) return false;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, text)) {
    LOG_ERR("APPS", "%s: app.json is not valid JSON", id.c_str());
    return false;
  }
  if (strcmp(doc["id"] | "", id.c_str()) != 0) {
    LOG_ERR("APPS", "%s: app.json id does not match its folder", id.c_str());
    return false;
  }
  if ((doc["api"] | 1) > kApiLevel) {
    LOG_ERR("APPS", "%s: needs app API %d, firmware has %d", id.c_str(), doc["api"] | 1, kApiLevel);
    return false;
  }
  // "runtime" picks the loader (API7.md §1): none = ELF / ui.json as before,
  // "lua" = a light app; an unknown runtime is never run as something else.
  const char* runtime = doc["runtime"] | "";
  if (runtime[0] && strcmp(runtime, "lua") != 0 && strcmp(runtime, "elf") != 0 && strcmp(runtime, "ui") != 0) {
    LOG_ERR("APPS", "%s: unknown runtime %s", id.c_str(), runtime);
    return false;
  }
  // API 8 rules (unknown permission names, the "reader" block): installStaged refuses such a
  // package, so only a folder copied in by hand gets here.
  std::string why;
  if (!manifest::check(doc, why)) {
    LOG_ERR("APPS", "%s: %s", id.c_str(), why.c_str());
    return false;
  }
  if (id == weread::kPackageId) {
    if (!weread::installed()) return false;
    app.builtin = Builtin::WeRead;  // Installed like a store app; launches the firmware reader.
  }
  app.id = id;
  app.api = doc["api"] | 1;
  perms::Declared declared;
  perms::classify(doc["permissions"], declared);
  app.permissions = declared.mask;
  bool engine = false;
  engines::Block block;
  if (engines::parseBlock(doc, engine, block, why) && engine) {
    app.readerFormats = std::move(block.formats);
    app.readerName = std::move(block.name);
  }
  app.name = doc["name"] | id.c_str();
  app.nameEn = doc["name_en"] | "";
  app.nameZhHant = doc["name_zh_hant"] | "";
  app.hasLua = !strcmp(runtime, "lua") && bobo::storage::exists(appFile(id, "main.lua").c_str());
  app.version = doc["version"] | "";
  app.description = doc["description"] | "";
  app.hasSettings = doc["settings"].is<JsonArrayConst>() && doc["settings"].size() > 0;
  const char* elf = doc["elf"] | "";
  app.hasElf = elf[0] && bobo::storage::exists(appFile(id, "app.elf").c_str());
  const char* mcp = doc["mcp"] | "";
  app.hasMcp = mcp[0] && bobo::storage::exists(appFile(id, "mcp.json").c_str());
  const char* ui = doc["ui"] | "";
  app.hasUi = ui[0] && !strchr(ui, '/') && !strstr(ui, "..") && bobo::storage::exists(appFile(id, ui).c_str());
  app.hasIcon = bobo::storage::exists(appFile(id, "icon.bin").c_str());
  // The marker's one word says where the app came from (installStaged).
  const std::string marker = appFile(id, sdpaths::kAppSourceFile);
  if (bobo::storage::exists(marker.c_str())) {
    std::string origin;
    bobo::storage::readFileToString("APPS", marker, 16, origin);
    while (!origin.empty() && (origin.back() == '\n' || origin.back() == '\r' || origin.back() == ' '))
      origin.pop_back();
    app.mineInstall = origin == kSourceMine;
    app.localInstall = !app.mineInstall;
  }
  return true;
}

// Side-loading: app folders copied to /apps/<id>/ (USB drive, web file
// manager; /.bobo is hidden there) move into the install root. An
// existing install is replaced but keeps its own data (state.json, user/), like a store update.
bool importSideloaded() {
  bobo::storage::File root = bobo::storage::open(kSideloadRoot);
  if (!root || !root.isDirectory()) return false;
  std::vector<std::string> ids;
  for (bobo::storage::File entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    char name[64];
    if (entry.isDirectory() && entry.getName(name, sizeof(name)) && validId(name)) ids.emplace_back(name);
  }
  root.close();
  bool imported = false;
  for (const auto& id : ids) {
    const std::string from = std::string(kSideloadRoot) + "/" + id;
    if (!bobo::storage::exists((from + "/app.json").c_str())) continue;
    std::string why;
    const bool ok = installStaged(id, from, "sideload", why);
    LOG_INF("APPS", "side-loaded %s: %s", id.c_str(), ok ? "installed" : why.c_str());
    imported |= ok;
  }
  return imported;
}

}  // namespace

namespace {
struct CardFolders {
  bool exists(const std::string& p) const { return bobo::storage::exists(p.c_str()); }
  bool move(const std::string& from, const std::string& to) const { return bobo::storage::rename(from.c_str(), to.c_str()); }
  bool drop(const std::string& p) const {
    auto file = bobo::storage::open(p.c_str());
    if (!file) return false;
    const bool dir = file.isDirectory();
    file.close();
    return dir ? bobo::storage::removeDir(p.c_str()) : bobo::storage::remove(p.c_str());
  }
};
std::mutex swapMutex;  // store, import and side-load share the recovery paths
}  // namespace

bool readInstalled(const std::string& id, AppInfo& app) { return validId(id.c_str()) && readManifest(id, app); }

uint32_t readerInstallGeneration() { return readerGeneration.load(); }

bool installStaged(const std::string& id, const std::string& staging, const char* origin, std::string& why,
                   const uint32_t generation) {
  if (!validId(id.c_str())) {
    why = "invalid app id";
    return false;
  }
  const bool reader = id == weread::kPackageId;
  std::unique_lock<std::mutex> lock(readerMutation, std::defer_lock);
  if (reader) lock.lock();
  if (reader && generation != readerInstallGeneration()) {
    why = "WeRead install was superseded by uninstall";
    return false;
  }
  if (reader && !weread::validPackageAt(staging)) {
    why = "WeRead package is invalid, unsupported or pending cleanup";
    return false;
  }
  // API 8: permissions and the reading-engine block (every install route ends here).
  {
    std::string text;
    JsonDocument doc(psramJson());
    if (!bobo::storage::readFileToString("APPS", staging + "/app.json", kManifestCap, text) ||
        deserializeJson(doc, text)) {
      why = "app.json missing or not valid JSON";
      return false;
    }
    if (!manifest::check(doc, why)) return false;
  }
  std::lock_guard<std::mutex> swapLock(swapMutex);
  bobo::storage::ensureDirectoryExists(kAppsRoot);
  // The marker comes from the installer, never from the package.
  const std::string marker = staging + "/" + sdpaths::kAppSourceFile;
  if (bobo::storage::exists(marker.c_str())) bobo::storage::remove(marker.c_str());
  if (origin && *origin && !bobo::storage::writeFile(marker.c_str(), String(origin)))
    LOG_ERR("APPS", "%s: could not mark the %s install", id.c_str(), origin);
  CardFolders files;
  const bool swapped = swapAppFolder(files, kAppsRoot, id, staging, why);
  if (reader) {
    weread::refreshInstalled();
    if (swapped && !weread::installed()) {
      why = "could not verify the installed WeRead package";
      return false;
    }
  }
  return swapped;
}

const char* AppInfo::label() const {
  switch (builtin) {
    case Builtin::BoBoRead:
      return tr(STR_BOBOREAD_APP);
    case Builtin::WeRead:
      return tr(STR_APP_WEREAD);
    case Builtin::Store:
      return tr(STR_APP_STORE);
    case Builtin::Assistant:
      return tr(STR_AI_ASSISTANT);
    case Builtin::Transfer:
      return tr(STR_HUB_TRANSFER);
    case Builtin::Journal:
      return tr(STR_APP_JOURNAL);
    case Builtin::Memory:
      return tr(STR_APP_MEMORY);
    case Builtin::Capsules:
      return tr(STR_APP_INBOX);
    case Builtin::Pomodoro:
      return tr(STR_POMO_APP_NAME);
    case Builtin::Weather:
      return tr(STR_WX_APP_NAME);
    case Builtin::Huabao:
      return tr(STR_POSTER_APP_NAME);
    case Builtin::Moments:
      return tr(STR_MOMENT_APP);
    case Builtin::ReadingStats:
      return tr(STR_RSTAT_APP_NAME);
    case Builtin::None:
      break;
  }
  if (!nameEn.empty() && !I18N.isChinese()) return nameEn.c_str();
  if (!nameZhHant.empty() && I18N.getLanguage() == Language::ZH_TW) return nameZhHant.c_str();
  return name.c_str();
}

BuiltinAbout builtinAbout(const std::string& id) {
  BuiltinAbout about;
  for (const auto& def : kBuiltinAbout) {
    if (id != def.id) continue;
    about.description = I18N.get(def.description);
    about.category = def.category;
    about.featureCount = def.featureCount < kMaxBuiltinFeatures ? def.featureCount : kMaxBuiltinFeatures;
    for (int i = 0; i < about.featureCount; ++i) about.features[i] = I18N.get(def.features[i]);
    break;
  }
  return about;
}

const char* uninstallPrompt(const std::string& id, const char* label) {
  return id == weread::kPackageId ? tr(STR_WEREAD_UNINSTALL_WARNING) : label;
}

bool validId(const char* id) {
  const size_t len = id ? strlen(id) : 0;
  if (len < 2 || len > 48) return false;
  if (!((id[0] >= 'a' && id[0] <= 'z') || (id[0] >= '0' && id[0] <= '9'))) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
  }
  return !strstr(id, "..") && !reservedId(id);
}

std::string appDir(const std::string& id) { return std::string(kAppsRoot) + "/" + id; }

std::string appFile(const std::string& id, const char* file) { return appDir(id) + "/" + file; }

std::vector<AppInfo> scanInstalled() {
  std::vector<AppInfo> out;
  bobo::storage::File root = bobo::storage::open(kAppsRoot);
  if (!root || !root.isDirectory()) return out;
  for (bobo::storage::File entry = root.openNextFile(); entry && out.size() < kMaxInstalled; entry = root.openNextFile()) {
    if (!entry.isDirectory()) continue;
    char name[64];
    if (entry.getName(name, sizeof(name)) == 0 || !validId(name)) continue;
    AppInfo app;
    if (readManifest(name, app)) out.push_back(std::move(app));
  }
  return out;
}

void Registry::scan() {
  const bool imported = importSideloaded();
  apps_.clear();
  apps_.reserve(std::size(kBuiltins) + 8);
  for (const auto& b : kBuiltins) {
    // 瞬间 needs the camera: the gate of the capsule photo (what the last probe found).
    if (b.kind == Builtin::Moments && !camera::present()) continue;
#if defined(BOBO_LITE) && BOBO_LITE
    // BoBoLite (no PSRAM): no store (its Lua / ELF apps need megabytes), no 微信读书 and no 画报
    // (large JSON and images).
    if (b.kind == Builtin::Store || b.kind == Builtin::Huabao) continue;
#endif
    AppInfo app;
    app.id = b.id;
    app.builtin = b.kind;
    if (b.kind == Builtin::BoBoRead) app.description = tr(STR_BOBOREAD_DESC);
    apps_.push_back(std::move(app));
  }
  const size_t builtins = apps_.size();
  std::string fingerprint;
#if defined(BOBO_LITE) && BOBO_LITE
  // Installed apps run a Lua VM or an ELF image that needs PSRAM: not offered on BoBoLite.
  if (false)
#endif
  for (auto& app : scanInstalled()) {
    fingerprint += app.id + "@" + app.version + (app.hasMcp ? "+mcp;" : ";");
    apps_.push_back(std::move(app));
  }
  scanned_ = true;
  // Store installs and updates, side-loads and removals all end in a rescan;
  // the launcher also rescans on every visit, which changes nothing.
  if (imported || fingerprint != fingerprint_) mcp::invalidateCatalog();
  fingerprint_ = std::move(fingerprint);
  LOG_INF("APPS", "%u apps (%u installed)", static_cast<unsigned>(apps_.size()),
          static_cast<unsigned>(apps_.size() - builtins));
}

const std::vector<AppInfo>& Registry::list() {
  if (!scanned_) scan();
  return apps_;
}

const AppInfo* Registry::find(const std::string& id) {
  for (const auto& app : list())
    if (app.id == id || (id == "weread" && app.builtin == Builtin::WeRead)) return &app;  // old home shortcuts
  return nullptr;
}

void Registry::invalidate() {
  scanned_ = false;
  engines::invalidateCatalog();
}

bool Registry::uninstall(const std::string& id) {
  if (!validId(id.c_str())) return false;
  bool ok;
  if (id == weread::kPackageId) {
    std::lock_guard<std::mutex> lock(readerMutation);
    ++readerGeneration;
    ok = weread::uninstall();
  } else {
    ok = bobo::storage::removeDir(appDir(id).c_str());
  }
  LOG_INF("APPS", "uninstall %s: %s", id.c_str(), ok ? "ok" : "failed");
  // Drop engine preferences and recent app links. Local books use the remaining handlers
  // for their formats; the user's permission switches stay (APPS-API8 §A.3).
  if (ok) {
    engines::forgetApp(id);
    RECENT_BOOKS.forgetApp(id);
  }
  invalidate();
  mcp::invalidateCatalog();
  return ok;
}

Registry& registry() {
  static Registry instance;
  return instance;
}

}  // namespace apps
