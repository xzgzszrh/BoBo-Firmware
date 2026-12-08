#pragma once

#include "AppVersion.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "util/PsramString.h"

// BoBo cloud app catalog, installs and the store's icon cache
// (docs/apps-platform.md, "App Store"). The network calls block: run them off
// the UI task. Catalog text lives in PSRAM (50 apps with their descriptions
// are tens of KB).
namespace apps {

struct StoreFile {
  psram::String path;  // where it goes inside the app folder
  psram::String url;
  psram::String sha256;  // lowercase hex
  uint32_t size = 0;
};

// 我的应用: where the account's own upload stands (catalog "mine" "status").
enum class MineStatus : uint8_t { Unknown, Pending, Approved, Private, Rejected };

struct StoreApp {
  psram::String id;
  psram::String name;
  psram::String nameEn;
  psram::String version;
  psram::String summary;
  psram::String category;       // slug (lifestyle, smart-home, ...), "other" when unknown
  psram::String categoryLabel;  // the server's label: shown for slugs this firmware does not know
  psram::String description;
  psram::String details;
  psram::String features;     // one feature per line
  psram::String permissions;  // one requirement per line
  psram::String changelog;
  psram::String developer;
  psram::String updated;  // YYYY-MM-DD of this version, empty when unknown
  uint32_t size = 0;
  uint32_t downloads = 0;
  uint16_t ratingTenths = 0;  // average x10; 0 with ratingCount 0 = not rated
  uint16_t ratingCount = 0;
  uint16_t minFirmwareBuild = 0;
  uint8_t api = 0;
  bool needsSetup = false;  // settings or sign-in on the BoBo website before its tools work
  bool light = false;       // "runtime": "lua": a 轻应用 (one package for every board)
  // Carried in the firmware, not the catalog (微信读书, weread::bundledAppJson): no files to
  // download, install() stages the built-in copy and checks it like a download.
  bool bundled = false;
  // From the catalog's "mine" list: the bound account's own upload, installable
  // on its devices before (or without) review. Unpublished versions come with
  // signed file URLs (fetched like any other); the install is marked
  // kSourceMine (AppRegistry.h).
  bool mine = false;
  MineStatus status = MineStatus::Unknown;  // mine only
  std::vector<StoreFile, psram::Allocator<StoreFile>> files;  // already chosen for this board

  // Name in the UI language.
  const char* label() const;
  const StoreFile* file(const char* path) const;
};

using StoreCatalog = std::vector<StoreApp, psram::Allocator<StoreApp>>;

// One catalog fetch: the published apps and, when the device's account owns
// apps, the account's own uploads.
struct StoreListing {
  StoreCatalog apps;         // "items": published for this board and firmware build
  StoreCatalog mine;         // "mine": empty when the cloud sent none (not bound, or no uploads)
  uint16_t mineSkipped = 0;  // "mine" entries this device cannot install (board, build, API, files)
  // The answer had a "mine" array: the bound account has uploads (maybe none for this board).
  bool mineListed = false;
};

// Apps published for this board and firmware build, and the bound account's
// own ones (the request carries the device token when there is one). The
// whole answer, "mine" included, stays within the 96 KB read cap. allMine keeps
// the "mine" entries for a newer API or build too (install_app says why it
// cannot install one, apps/InstallTaskRunner.h).
bool fetchCatalog(StoreListing& out, std::string& error, bool allMine = false);

// Downloads every file into a staging folder, checks its sha256, then swaps
// the folder in. An update keeps the app's state.json. `progress` gets bytes
// done / total. A "mine" app is marked as a 我的应用 install; a store app's
// install removes that marker.
// Background install: pass deferred to postpone the swap if the target is in use.
bool install(const StoreApp& app, const std::function<void(uint32_t, uint32_t)>& progress, std::string& error,
             uint32_t readerGeneration, bool* deferred = nullptr);

// Icon cache of apps not installed yet: /.bobo/store/icons/<id>-<version>.bin,
// a copy of the catalog's icon.bin. fetchIcon downloads it (sha256-checked)
// and removes the icons of the app's older versions.
std::string iconCachePath(const StoreApp& app);
bool fetchIcon(const StoreApp& app);

// Store categories in the order the 分类 tab lists them ("other" last).
int categoryCount();
const char* categorySlug(int index);
// Position of slug in that order; unknown slugs are "other".
int categoryIndex(const char* slug);
// Label in the UI language; unknown slugs show fallback (the server's label) or 其他.
const char* categoryLabel(const char* slug, const char* fallback = nullptr);

// 待审核 / 已通过 / 仅自己 / 未通过 in the UI language; nullptr for Unknown.
const char* mineStatusLabel(MineStatus status);

// "21 KB", "1.2 MB".
std::string sizeText(uint32_t bytes);

}  // namespace apps
