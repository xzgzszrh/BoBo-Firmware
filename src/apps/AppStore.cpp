#include "AppStore.h"

#include <ArduinoJson.h>
#include <CryptoPsa.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <SdPaths.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "AppArch.h"
#include "AppInUse.h"
#include "AppKind.h"
#include "AppRegistry.h"
#include "network/CloudLinks.h"
#include "StoreCatalogParse.h"
#include "WeReadInstall.h"
#include <bobo/net_https.h>
#include "network/BoBoCloud.h"
#include "network/FirmwareBoardTag.h"
#include "util/PsramJson.h"

namespace apps {
namespace {

// The whole catalog answer, published apps and "mine" together.
constexpr size_t kCatalogCap = 96 * 1024;
constexpr uint32_t kMaxIconBytes = 1024;
constexpr int kTimeoutMs = 30000;
constexpr const char* kStoreDir = sdpaths::kStoreDir;
constexpr const char* kIconDir = sdpaths::kStoreIconsDir;

struct CategoryDef {
  const char* slug;
  StrId label;
};
constexpr CategoryDef kCategories[] = {
    {"lifestyle", StrId::STR_STORE3_CAT_LIFESTYLE},   {"reading", StrId::STR_STORE3_CAT_READING},
    {"efficiency", StrId::STR_STORE3_CAT_EFFICIENCY}, {"tools", StrId::STR_STORE3_CAT_TOOLS},
    {"smart-home", StrId::STR_STORE3_CAT_SMART_HOME}, {"study", StrId::STR_STORE3_CAT_STUDY},
    {"library", StrId::STR_STORE3_CAT_LIBRARY},       {"fun", StrId::STR_STORE3_CAT_FUN},
    {"other", StrId::STR_STORE3_CAT_OTHER},
};
constexpr int kCategoryCount = static_cast<int>(sizeof(kCategories) / sizeof(kCategories[0]));

void appendFirmwareApp(StoreListing& out) {
#if (!defined(BOBO_LITE) || !BOBO_LITE) && (!defined(BOBO_PLATFORM_SIFLI) || !BOBO_PLATFORM_SIFLI)
  // 微信读书 ships inside the firmware and can be reinstalled without a cloud.
  if (const char* manifest = weread::bundledAppJson()) {
    JsonDocument doc(psramJson());
    StoreApp bundled;
    if (!deserializeJson(doc, manifest) &&
        parseBundled(doc.as<JsonVariantConst>(), "reading", weread::bundledSize(), bundled) &&
        appendBundled(out, std::move(bundled)))
      LOG_INF("STORE", "listing the built-in %s", weread::kPackageId);
  }
#else
  (void)out;
#endif
}

std::string hex(const uint8_t* data, size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out += kHex[data[i] >> 4];
    out += kHex[data[i] & 15];
  }
  return out;
}

// A file of an unpublished "mine" version has a signed URL (?exp=&sig=, a
// week long): fetched like any other, no token; a stale one answers 404.
bool download(const StoreFile& file, const std::string& dest, uint32_t& done, const uint32_t total,
              const std::function<void(uint32_t, uint32_t)>& progress) {
  const auto url = cloudlinks::publicLink(file.url.c_str());
  if (url.empty()) return false;  // applies to absolute/signed URLs too
  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("STORE", dest, out)) return false;
  crypto::Sha256 sha;
  uint32_t written = 0;
  bool ok = true;
  int status = 0;
  const bool completed = bobo::net::https::stream(
      "GET", url, {}, std::string(), kTimeoutMs,
      [&](const uint8_t* data, size_t len) {
        if (written + len > file.size || out.write(data, len) != len) {
          ok = false;
          return false;
        }
        sha.update(data, len);
        written += len;
        done += len;
        if (progress) progress(done, total);
        return true;
      },
      nullptr, status);
  out.close();
  uint8_t digest[crypto::SHA256_SIZE];
  if (!completed || status != 200 || !ok || written != file.size || !sha.finish(digest)) {
    LOG_ERR("STORE", "%s: download failed (HTTP %d, %u/%u bytes)", file.path.c_str(), status,
            static_cast<unsigned>(written), static_cast<unsigned>(file.size));
    return false;
  }
  if (file.sha256 != hex(digest, sizeof(digest)).c_str()) {
    LOG_ERR("STORE", "%s: sha256 mismatch", file.path.c_str());
    return false;
  }
  return true;
}

// Removes <id>-<other version>.bin from the icon cache. Versions are X.Y.Z,
// so a name whose rest still holds a '-' belongs to a longer id.
void pruneIcons(const psram::String& id, const std::string& keep) {
  bobo::storage::File dir = bobo::storage::open(kIconDir);
  if (!dir || !dir.isDirectory()) return;
  std::vector<std::string> stale;
  for (bobo::storage::File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    char name[96];
    if (entry.isDirectory() || entry.getName(name, sizeof(name)) == 0) continue;
    const size_t len = strlen(name);
    if (len <= id.size() + 5 || strncmp(name, id.c_str(), id.size()) != 0 || name[id.size()] != '-') continue;
    const char* rest = name + id.size() + 1;
    if (strchr(rest, '-') || strcmp(name + len - 4, ".bin") != 0) continue;
    const std::string path = std::string(kIconDir) + "/" + name;
    if (path != keep) stale.push_back(path);
  }
  dir.close();
  for (const auto& path : stale) bobo::storage::remove(path.c_str());
}

}  // namespace

const char* StoreApp::label() const {
  if (!nameEn.empty() && !I18N.isChinese()) return nameEn.c_str();
  return name.empty() ? id.c_str() : name.c_str();
}

const StoreFile* StoreApp::file(const char* path) const {
  for (const auto& f : files)
    if (f.path == path) return &f;
  return nullptr;
}

bool fetchCatalog(StoreListing& out, std::string& error, const bool allMine) {
  out.apps.clear();
  out.mine.clear();
  out.mineSkipped = 0;
  out.mineListed = false;
  const auto catalog = cloudlinks::endpoint("/api/store/v2/catalog?board=");
  if (catalog.empty()) {
    appendFirmwareApp(out);
    error.clear();
    return true;  // built-ins and local imports do not need a remote catalog
  }
  const std::string board(board_tag::boardName(), board_tag::boardNameLen());
  const std::string url = catalog + board +
                          "&build=" + std::to_string(BOBO_FIRMWARE_BUILD) + "&api=" + std::to_string(kApiLevel) +
                          // This firmware runs light apps (API7.md §2: only a real engine says lua=1).
                          "&lua=1"
#if (!defined(BOBO_LITE) || !BOBO_LITE) && (!defined(BOBO_PLATFORM_SIFLI) || !BOBO_PLATFORM_SIFLI)
                          // The SiFli snapshot must opt in separately after its reader lifecycle is ported.
                          "&wereadReader=1"
#endif
                          "&arch=" + arch::kId + "&limit=50";
  std::vector<bobo::net::https::Header> headers{{"Accept", "application/json"}};
  // The device token lets the cloud add the bound account's own apps ("mine").
  std::string bearer = bobocloud::authorization();
  if (!bearer.empty()) headers.push_back({"Authorization", std::move(bearer)});
  bobo::net::https::Response response;
  bool ok = bobo::net::https::request("GET", url, headers, std::string(), kCatalogCap, kTimeoutMs, response);
  if (ok && (response.status == 401 || response.status == 403) && headers.size() > 1) {
    // A token the cloud no longer takes must not cost the published store: ask again without it.
    LOG_INF("STORE", "catalog: HTTP %d with the device token, asking without it", response.status);
    headers.pop_back();
    response = bobo::net::https::Response{};
    ok = bobo::net::https::request("GET", url, headers, std::string(), kCatalogCap, kTimeoutMs, response);
  }
  if (!ok || response.status != 200 || response.truncated) {
    LOG_ERR("STORE", "catalog: HTTP %d%s", response.status, response.truncated ? " (over the read cap)" : "");
    error = tr(STR_STORE_NETWORK_ERROR);
    return false;
  }
  JsonDocument doc(psramJson());
  const DeserializationError parsed = deserializeJson(doc, response.body);
  std::string().swap(response.body);  // the document holds its own copy
  if (parsed) {
    error = tr(STR_STORE_NETWORK_ERROR);
    return false;
  }
  parseCatalog(doc.as<JsonVariantConst>(), allMine ? CatalogLimits{} : CatalogLimits{kApiLevel, BOBO_FIRMWARE_BUILD},
               out);
  appendFirmwareApp(out);
  LOG_INF("STORE", "catalog: %u apps, %u mine (%s, %u skipped) for %s", static_cast<unsigned>(out.apps.size()),
          static_cast<unsigned>(out.mine.size()), out.mineListed ? "listed" : "none", static_cast<unsigned>(out.mineSkipped),
          board.c_str());
  return true;
}

bool install(const StoreApp& app, const std::function<void(uint32_t, uint32_t)>& progress, std::string& error,
             uint32_t readerGeneration, bool* deferred) {
  if (deferred) *deferred = false;
  error = tr(STR_STORE_INSTALL_FAILED);
  const std::string id(app.id.c_str());
  if (!validId(id.c_str()) || (!cloudlinks::enabled && !app.bundled)) return false;
  const std::string staging = std::string(kAppsRoot) + "/.new-" + id;
  if (bobo::storage::exists(staging.c_str()) && !bobo::storage::removeDir(staging.c_str())) return false;
  if (!bobo::storage::ensureDirectoryExists(staging.c_str())) return false;

  uint32_t done = 0;

  if (app.bundled) {
    // The firmware's own copy: no download; the manifest check and the swap below as for one.
    if (!weread::stageBundled(staging)) {
      bobo::storage::removeDir(staging.c_str());
      return false;
    }
    done = app.size;
    if (progress) progress(done, app.size);
  }

  for (const auto& file : app.files) {
    const std::string path(file.path.c_str());
    const std::string dest = staging + "/" + path;
    const size_t slash = path.rfind('/');
    if (slash != std::string::npos) bobo::storage::ensureDirectoryExists((staging + "/" + path.substr(0, slash)).c_str());
    if (!download(file, dest, done, app.size, progress)) {
      bobo::storage::removeDir(staging.c_str());
      return false;
    }
  }

  // Every catalog file is installed, whatever its name (ui.json, data files).
  // A manifest naming a ui file the catalog left out still installs: the app
  // then opens the generic tool panel instead of its screens.
  {
    std::string manifest;
    JsonDocument doc(psramJson());
    if (!bobo::storage::readFileToString("STORE", staging + "/app.json", 32 * 1024, manifest) ||
        deserializeJson(doc, manifest) || id != (doc["id"] | "") || app.version != (doc["version"] | "")) {
      LOG_ERR("STORE", "%s: manifest does not match the catalog", id.c_str());
      bobo::storage::removeDir(staging.c_str());
      return false;
    }
    const char* ui = doc["ui"] | "";
    if (ui[0] && !bobo::storage::exists((staging + "/" + ui).c_str()))
      LOG_ERR("STORE", "%s: app.json names %s but the catalog has no such file", id.c_str(), ui);
  }

  // Swap in: the app's own data (state.json, user/) survives updates; caches do not.
  // A 我的应用 install carries its marker; a store install (also the published
  // version of a former 我的应用 app) drops it.
  std::string why;
  bool installed = false;
  const auto commit = [&] { installed = installStaged(id, staging, app.mine ? kSourceMine : nullptr, why, readerGeneration); };
  if (!deferred) {
    commit();
  } else if (!AppInUse::whileIdle(id, commit)) {
    *deferred = true;  // opened during the download: never swap beneath it
    bobo::storage::removeDir(staging.c_str());
    return false;
  }
  if (!installed) {
    LOG_ERR("STORE", "%s: %s", id.c_str(), why.c_str());
    return false;
  }
  // The caller invalidates the registry on the UI task; this runs on a worker.
  LOG_INF("STORE", "installed %s %s%s (%u bytes)", id.c_str(), app.version.c_str(), app.mine ? " (mine)" : "",
          static_cast<unsigned>(done));
  error.clear();
  return true;
}

std::string iconCachePath(const StoreApp& app) {
  return std::string(kIconDir) + "/" + app.id.c_str() + "-" + app.version.c_str() + ".bin";
}

bool fetchIcon(const StoreApp& app) {
  if (!cloudlinks::enabled) return false;
  const StoreFile* icon = app.file("icon.bin");
  if (!icon || icon->size == 0 || icon->size > kMaxIconBytes || app.version.empty()) return false;
  bobo::storage::ensureDirectoryExists(kStoreDir);
  if (!bobo::storage::ensureDirectoryExists(kIconDir)) return false;
  const std::string path = iconCachePath(app);
  const std::string part = path + ".part";
  uint32_t done = 0;
  if (!download(*icon, part, done, icon->size, {})) {
    bobo::storage::remove(part.c_str());
    return false;
  }
  if (bobo::storage::exists(path.c_str())) bobo::storage::remove(path.c_str());
  if (!bobo::storage::rename(part.c_str(), path.c_str())) {
    bobo::storage::remove(part.c_str());
    return false;
  }
  pruneIcons(app.id, path);
  return true;
}

int categoryCount() { return kCategoryCount; }

const char* categorySlug(const int index) {
  return kCategories[index >= 0 && index < kCategoryCount ? index : kCategoryCount - 1].slug;
}

int categoryIndex(const char* slug) {
  for (int i = 0; slug && i < kCategoryCount; ++i)
    if (!strcmp(kCategories[i].slug, slug)) return i;
  return kCategoryCount - 1;
}

const char* categoryLabel(const char* slug, const char* fallback) {
  const int index = categoryIndex(slug);
  if (index == kCategoryCount - 1 && slug && strcmp(slug, "other") != 0 && fallback && *fallback) return fallback;
  return I18N.get(kCategories[index].label);
}

const char* appKindLabel(const AppKind kind) {
  switch (kind) {
    case AppKind::Light:
      return tr(STR_LUA_KIND_LIGHT);
    case AppKind::Native:
      return tr(STR_LUA_KIND_NATIVE);
    case AppKind::None:
      break;
  }
  return nullptr;
}

const char* mineStatusLabel(const MineStatus status) {
  switch (status) {
    case MineStatus::Pending:
      return tr(STR_MINE_STATUS_PENDING);
    case MineStatus::Approved:
      return tr(STR_MINE_STATUS_APPROVED);
    case MineStatus::Private:
      return tr(STR_MINE_STATUS_PRIVATE);
    case MineStatus::Rejected:
      return tr(STR_MINE_STATUS_REJECTED);
    case MineStatus::Unknown:
      break;
  }
  return nullptr;
}

std::string sizeText(const uint32_t bytes) {
  char text[24];
  if (bytes >= 1024 * 1024)
    snprintf(text, sizeof(text), "%.1f MB", bytes / (1024.0 * 1024.0));
  else
    snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>((bytes + 1023) / 1024));
  return text;
}

}  // namespace apps
