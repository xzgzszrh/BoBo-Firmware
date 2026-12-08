#include "StoreCatalogParse.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "AppRegistry.h"

namespace apps {
namespace {

constexpr uint32_t kMaxAppBytes = 2 * 1024 * 1024;
// The server trims these already (bobo-cloud lib/store-catalog.ts LIMITS, in
// characters); the byte caps only bound what a misbehaving server can make
// the device keep.
constexpr size_t kMaxShortBytes = 256;
constexpr size_t kMaxDescriptionBytes = 2048;
constexpr size_t kMaxDetailsBytes = 4096;
constexpr size_t kMaxChangelogBytes = 1536;
constexpr size_t kMaxLines = 8;
constexpr size_t kMaxLineBytes = 320;

// Store paths are flat or one folder deep, made of safe characters.
bool safeRelativePath(const psram::String& path) {
  if (path.empty() || path.size() > 64 || path[0] == '/' || path.find("..") != psram::String::npos) return false;
  for (const char c : path)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
          c == '-' || c == '/'))
      return false;
  // The app's own data (state.json, user/) is never part of a package.
  return path != "state.json" && path.rfind("user/", 0) != 0;
}

// Copies at most maxBytes of text, cut on a UTF-8 character boundary.
void assignCapped(psram::String& out, const char* text, const size_t maxBytes) {
  size_t len = text ? strlen(text) : 0;
  if (len > maxBytes) {
    len = maxBytes;
    while (len > 0 && (static_cast<uint8_t>(text[len]) & 0xC0) == 0x80) --len;
  }
  out.assign(text ? text : "", len);
}

// A JSON array of strings as one line each (newlines inside a line become spaces).
void assignLines(psram::String& out, JsonVariantConst value) {
  out.clear();
  size_t count = 0;
  for (JsonVariantConst line : value.as<JsonArrayConst>()) {
    const char* text = line | "";
    if (!*text) continue;
    psram::String one;
    assignCapped(one, text, kMaxLineBytes);
    for (char& c : one)
      if (c == '\n' || c == '\r') c = ' ';
    if (!out.empty()) out += '\n';
    out += one;
    if (++count >= kMaxLines) break;
  }
}

// One catalog entry (the same shape in "items" and "mine"). False when this
// device cannot install it as listed.
bool parseEntry(JsonObjectConst item, StoreApp& app) {
  assignCapped(app.id, item["id"] | "", 48);
  if (!validId(app.id.c_str())) return false;
  assignCapped(app.name, item["name"] | app.id.c_str(), kMaxShortBytes);
  assignCapped(app.nameEn, item["nameEn"] | "", kMaxShortBytes);
  assignCapped(app.version, item["version"] | "", 32);
  assignCapped(app.summary, item["summary"] | "", kMaxShortBytes * 2);
  const char* category = item["category"] | "";
  assignCapped(app.category, categorySlug(categoryIndex(category)), 32);
  if (strcmp(app.category.c_str(), "other") == 0 && *category)
    assignCapped(app.categoryLabel, item["categoryLabel"] | "", 64);
  assignCapped(app.description, item["description"] | "", kMaxDescriptionBytes);
  assignCapped(app.details, item["details"] | "", kMaxDetailsBytes);
  assignLines(app.features, item["features"]);
  assignLines(app.permissions, item["permissions"]);
  assignCapped(app.changelog, item["changelog"] | "", kMaxChangelogBytes);
  assignCapped(app.developer, item["developer"] | "", 128);
  const char* updated = item["updatedAt"] | "";
  if (strlen(updated) >= 10) app.updated.assign(updated, 10);
  app.downloads = item["downloads"] | 0u;
  const float avg = item["rating"]["avg"] | 0.0f;
  app.ratingCount = static_cast<uint16_t>(std::min<unsigned>(item["rating"]["count"] | 0u, 65535u));
  app.ratingTenths = app.ratingCount ? static_cast<uint16_t>(std::lround(std::max(0.0f, avg) * 10)) : 0;
  app.minFirmwareBuild = static_cast<uint16_t>(std::min<unsigned>(item["minFirmwareBuild"] | 0u, 65535u));
  app.api = static_cast<uint8_t>(std::min<unsigned>(item["api"] | 0u, 255u));
  app.needsSetup = item["needsSetup"] | false;
  app.light = strcmp(item["runtime"] | "", "lua") == 0;
  bool valid = true;
  bool hasManifest = false;
  JsonArrayConst files = item["files"].as<JsonArrayConst>();
  app.files.reserve(files.size());
  for (JsonObjectConst f : files) {
    StoreFile file;
    assignCapped(file.path, f["path"] | "", 80);
    assignCapped(file.url, f["url"] | "", 512);
    assignCapped(file.sha256, f["sha256"] | "", 64);
    file.size = f["size"] | 0u;
    if (!safeRelativePath(file.path) || file.url.empty() || file.sha256.size() != 64) valid = false;
    if (file.path == "app.json") hasManifest = true;
    app.size += file.size;
    app.files.push_back(std::move(file));
  }
  return valid && hasManifest && app.size <= kMaxAppBytes;
}

}  // namespace

bool parseBundled(JsonVariantConst manifest, const char* category, const uint32_t size, StoreApp& app) {
  assignCapped(app.id, manifest["id"] | "", 48);
  if (!validId(app.id.c_str())) return false;
  assignCapped(app.name, manifest["name"] | app.id.c_str(), kMaxShortBytes);
  assignCapped(app.nameEn, manifest["name_en"] | "", kMaxShortBytes);
  assignCapped(app.version, manifest["version"] | "", 32);
  assignCapped(app.description, manifest["description"] | "", kMaxDescriptionBytes);
  assignCapped(app.details, manifest["details"] | "", kMaxDetailsBytes);
  assignLines(app.features, manifest["features"]);
  assignLines(app.permissions, manifest["permissions"]);
  assignCapped(app.changelog, manifest["changelog"] | "", kMaxChangelogBytes);
  assignCapped(app.developer, manifest["developer"] | "", 128);
  assignCapped(app.category, categorySlug(categoryIndex(category)), 32);
  app.api = static_cast<uint8_t>(std::min<unsigned>(manifest["api"] | 0u, 255u));
  app.light = strcmp(manifest["runtime"] | "", "lua") == 0;
  app.size = size;
  app.bundled = true;
  app.files.clear();
  return !app.version.empty();
}

bool appendBundled(StoreListing& listing, StoreApp&& app) {
  if (std::any_of(listing.apps.begin(), listing.apps.end(), [&](const StoreApp& a) { return a.id == app.id; }))
    return false;
  listing.apps.push_back(std::move(app));
  return true;
}

MineStatus parseMineStatus(const char* text) {
  if (!text) return MineStatus::Unknown;
  if (!strcmp(text, "pending")) return MineStatus::Pending;
  if (!strcmp(text, "approved")) return MineStatus::Approved;
  if (!strcmp(text, "private")) return MineStatus::Private;
  if (!strcmp(text, "rejected")) return MineStatus::Rejected;
  return MineStatus::Unknown;
}

void parseCatalog(JsonVariantConst root, const CatalogLimits& limits, StoreListing& listing) {
  listing.apps.clear();
  listing.mine.clear();
  listing.mineSkipped = 0;
  listing.mineListed = root["mine"].is<JsonArrayConst>();

  JsonArrayConst items = root["items"].as<JsonArrayConst>();
  if (items.isNull()) items = root["apps"].as<JsonArrayConst>();
  listing.apps.reserve(items.size());
  for (JsonObjectConst item : items) {
    StoreApp app;
    if (parseEntry(item, app)) listing.apps.push_back(std::move(app));
  }

  JsonArrayConst mine = root["mine"].as<JsonArrayConst>();  // null unless an array: none
  listing.mine.reserve(std::min(mine.size(), kMaxMine));
  uint32_t skipped = 0;
  for (JsonVariantConst entry : mine) {
    JsonObjectConst item = entry.as<JsonObjectConst>();
    StoreApp app;
    app.mine = true;
    const bool usable = !item.isNull() && listing.mine.size() < kMaxMine && parseEntry(item, app) &&
                        !(limits.apiLevel > 0 && app.api > limits.apiLevel) &&
                        !(limits.firmwareBuild > 0 && app.minFirmwareBuild > limits.firmwareBuild) &&
                        std::none_of(listing.mine.begin(), listing.mine.end(),
                                     [&](const StoreApp& other) { return other.id == app.id; });
    if (!usable) {
      ++skipped;
      continue;
    }
    app.status = parseMineStatus(item["status"] | "");
    if (app.status == MineStatus::Unknown && (item["private"] | false)) app.status = MineStatus::Private;
    listing.mine.push_back(std::move(app));
  }
  listing.mineSkipped = static_cast<uint16_t>(std::min<uint32_t>(skipped, 65535u));
}

}  // namespace apps
