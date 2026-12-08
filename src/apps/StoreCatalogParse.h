#pragma once

#include <ArduinoJson.h>

#include "AppStore.h"

// The JSON half of apps::fetchCatalog, kept free of the network, the SD card
// and I18n so the host tests (test/app_store_catalog) compile it as it is.
namespace apps {

// What this firmware can run: "mine" entries beyond it are skipped (the
// published "items" are filtered by the cloud from the query, as before).
struct CatalogLimits {
  int apiLevel = 0;       // kApiLevel; 0 = no check
  int firmwareBuild = 0;  // BOBO_FIRMWARE_BUILD; 0 = no check
};

// A v2 catalog document (GET /api/store/v2/catalog) into `listing`: "items"
// (the published apps, read exactly as before; "apps" when a cloud names the
// list so) and "mine" (the bound account's own uploads, same entry shape plus
// "private" and "status"; a missing or malformed "mine" means none). Entries
// without a valid id, safe paths, sha256 and app.json, or over the size cap,
// are dropped; dropped "mine" entries (and duplicates, entries for a newer
// API or build, entries past kMaxMine) count in listing.mineSkipped;
// listing.mineListed says whether "mine" was there at all (the cloud sends it,
// maybe empty, only to a bound device whose account has uploads). Unknown
// keys are ignored.
void parseCatalog(JsonVariantConst root, const CatalogLimits& limits, StoreListing& listing);

// A package the firmware carries (its app.json) as a published catalog entry: name,
// version, texts and API from the manifest, `category` as its slug, `size` its bytes,
// bundled set and no files. False without a valid id or a version.
bool parseBundled(JsonVariantConst manifest, const char* category, uint32_t size, StoreApp& app);
// Lists `app` with the published apps unless the cloud already lists that id (the
// cloud's entry wins: it may be newer). True when added.
bool appendBundled(StoreListing& listing, StoreApp&& app);

// "pending" | "approved" | "private" | "rejected"; anything else is Unknown.
MineStatus parseMineStatus(const char* text);

// At most this many "mine" entries are kept (the published list is capped
// at 50 by the query's limit=50).
constexpr size_t kMaxMine = 50;

}  // namespace apps
