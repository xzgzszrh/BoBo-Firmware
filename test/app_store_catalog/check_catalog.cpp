// Host checks of the store catalog parser (src/apps/StoreCatalogParse.cpp, compiled as it is):
// the published "items" and the account's own "mine" list. Run by run_tests.py.
#include <ArduinoJson.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "apps/AppKind.h"
#include "apps/StoreCatalogParse.h"

// --- what the parser takes from the rest of the firmware (AppRegistry.cpp, AppStore.cpp) ---------------

namespace apps {

// AppRegistry.cpp's rule, without the built-in id list (only "store" is reserved here).
bool validId(const char* id) {
  const size_t len = id ? strlen(id) : 0;
  if (len < 2 || len > 48) return false;
  if (!((id[0] >= 'a' && id[0] <= 'z') || (id[0] >= '0' && id[0] <= '9'))) return false;
  for (size_t i = 0; i < len; ++i) {
    const char c = id[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
  }
  return !strstr(id, "..") && strcmp(id, "store") != 0;
}

namespace {
constexpr const char* kSlugs[] = {"lifestyle", "reading", "efficiency", "tools", "smart-home",
                                  "study",     "library", "fun",        "other"};
constexpr int kSlugCount = static_cast<int>(sizeof(kSlugs) / sizeof(kSlugs[0]));
}  // namespace

const char* categorySlug(const int index) { return kSlugs[index >= 0 && index < kSlugCount ? index : kSlugCount - 1]; }

int categoryIndex(const char* slug) {
  for (int i = 0; slug && i < kSlugCount; ++i)
    if (!strcmp(kSlugs[i], slug)) return i;
  return kSlugCount - 1;
}

}  // namespace apps

// --- checks ---------------------------------------------------------------------------------------------

namespace {

int failures = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                       \
    }                                                                   \
  } while (0)

#define CHECK_STR(a, b)                                                                        \
  do {                                                                                         \
    const std::string va(a), vb(b);                                                            \
    if (va != vb) {                                                                            \
      std::fprintf(stderr, "%s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, va.c_str(), vb.c_str()); \
      ++failures;                                                                              \
    }                                                                                          \
  } while (0)

constexpr apps::CatalogLimits kFirmware{6, 200};  // this firmware: API 6, build 200

std::string readFile(const char* path) {
  std::ifstream in(path, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

bool parse(const std::string& json, const apps::CatalogLimits& limits, apps::StoreListing& out) {
  JsonDocument doc;
  if (deserializeJson(doc, json)) return false;
  apps::parseCatalog(doc.as<JsonVariantConst>(), limits, out);
  return true;
}

const apps::StoreApp* byId(const apps::StoreCatalog& list, const char* id) {
  for (const auto& app : list)
    if (app.id == id) return &app;
  return nullptr;
}

std::string str(const psram::String& s) { return std::string(s.c_str(), s.size()); }

// The sample: published apps read as they always were, the account's own next to them.
void sample(const char* path) {
  apps::StoreListing listing;
  const std::string json = readFile(path);
  CHECK(!json.empty());
  CHECK(json.size() < 96 * 1024);
  CHECK(parse(json, kFirmware, listing));

  // "items": the two valid entries, in order; Bad_ID and no-manifest are dropped.
  CHECK(listing.apps.size() == 2);
  if (listing.apps.size() == 2) {
    const auto& weather = listing.apps[0];
    CHECK_STR(str(weather.id), "weather-plus");
    CHECK_STR(str(weather.name), "天气加强");
    CHECK_STR(str(weather.nameEn), "Weather Plus");
    CHECK_STR(str(weather.version), "1.2.0");
    CHECK_STR(str(weather.category), "lifestyle");
    CHECK_STR(str(weather.features), "七天预报\n降水 提醒");
    CHECK_STR(str(weather.updated), "2026-11-18");
    CHECK(weather.ratingTenths == 45 && weather.ratingCount == 9);
    CHECK(weather.minFirmwareBuild == 194 && weather.api == 5);
    CHECK(weather.files.size() == 3 && weather.size == 512 + 2048 + 200);
    CHECK(!weather.mine && weather.status == apps::MineStatus::Unknown);
    const auto& notes = listing.apps[1];
    CHECK_STR(str(notes.id), "notes");
    CHECK_STR(str(notes.category), "other");
    CHECK_STR(str(notes.categoryLabel), "新分类");
    CHECK(!notes.mine);
  }

  // "mine": five usable entries with their review status; five dropped.
  CHECK(listing.mine.size() == 5);
  CHECK(listing.mineSkipped == 5);
  CHECK(listing.mineListed);
  const apps::StoreApp* notes = byId(listing.mine, "notes");
  CHECK(notes && notes->mine && notes->status == apps::MineStatus::Pending);
  CHECK(notes && str(notes->version) == "1.3.0" && notes->files.size() == 2 && notes->size == 310 + 950);
  CHECK(notes && str(notes->changelog) == "新增标签");
  const apps::StoreApp* timer = byId(listing.mine, "my-timer");
  CHECK(timer && timer->status == apps::MineStatus::Private && str(timer->version) == "0.1.0");  // the first one
  // A signed URL of an unpublished version is kept as it is.
  CHECK(timer && str(timer->files[0].url) ==
                     "https://store.example.invalid/api/store/v1/files/my-timer/0.1.0/app.json"
                     "?exp=1795737600&sig=0123456789abcdef0123456789abcdef");
  const apps::StoreApp* rejected = byId(listing.mine, "rejected-one");
  CHECK(rejected && rejected->status == apps::MineStatus::Rejected);
  const apps::StoreApp* approved = byId(listing.mine, "approved-one");
  CHECK(approved && approved->status == apps::MineStatus::Approved);
  const apps::StoreApp* odd = byId(listing.mine, "odd-status");
  CHECK(odd && odd->status == apps::MineStatus::Private);  // unknown status, "private": true
  CHECK(!byId(listing.mine, "too-new"));                    // API 7 on an API 6 firmware
  CHECK(!byId(listing.mine, "needs-201"));                  // build 201 on build 200
  CHECK(!byId(listing.mine, "unsafe-path"));
  for (const auto& app : listing.mine) CHECK(app.mine);

  // Without limits the API / build checks are off.
  apps::StoreListing open;
  CHECK(parse(json, apps::CatalogLimits{}, open));
  CHECK(open.mine.size() == 7 && open.mineSkipped == 3);
  CHECK(byId(open.mine, "too-new") && byId(open.mine, "needs-201"));
}

// No "mine" (not bound, or no uploads), or one that is not an array: none, nothing skipped.
void noMine() {
  const std::string items =
      R"({"items":[{"id":"a1","version":"1.0.0","files":[{"path":"app.json","url":"/a","sha256":)"
      R"("0000000000000000000000000000000000000000000000000000000000000000","size":1}]}])";
  for (const char* tail : {"", R"(,"mine":null)", R"(,"mine":{})", R"(,"mine":"x")", R"(,"mine":[])"}) {
    const std::string json = items + tail + "}";
    apps::StoreListing listing;
    CHECK(parse(json, kFirmware, listing));
    CHECK(listing.apps.size() == 1);
    CHECK(listing.mine.empty() && listing.mineSkipped == 0);
    // Only an array is a list: "mine": [] = uploads, none for this board; anything else = none.
    CHECK(listing.mineListed == (std::strcmp(tail, R"(,"mine":[])") == 0));
  }
  // A cloud that names the published list "apps".
  apps::StoreListing listing;
  CHECK(parse(R"({"apps":[{"id":"a2","version":"1.0.0","files":[{"path":"app.json","url":"/a","sha256":)"
              R"("0000000000000000000000000000000000000000000000000000000000000000","size":1}]}]})",
              kFirmware, listing));
  CHECK(listing.apps.size() == 1 && listing.mine.empty());
  // An empty document.
  CHECK(parse("{}", kFirmware, listing));
  CHECK(listing.apps.empty() && listing.mine.empty() && listing.mineSkipped == 0 && !listing.mineListed);
}

// At most kMaxMine entries are kept; the rest count as skipped.
void cap() {
  std::string json = R"({"items":[],"mine":[)";
  for (int i = 0; i < 60; ++i) {
    char entry[256];
    std::snprintf(entry, sizeof(entry),
                  R"(%s{"id":"app-%02d","version":"1.0.0","private":true,"status":"private","files":[)"
                  R"({"path":"app.json","url":"/f","sha256":"%s","size":1}]})",
                  i ? "," : "", i, "0000000000000000000000000000000000000000000000000000000000000000");
    json += entry;
  }
  json += "]}";
  apps::StoreListing listing;
  CHECK(parse(json, kFirmware, listing));
  CHECK(listing.mine.size() == apps::kMaxMine);
  CHECK(listing.mineSkipped == 60 - apps::kMaxMine);
  CHECK(str(listing.mine.front().id) == "app-00" && str(listing.mine.back().id) == "app-49");
}

void status() {
  CHECK(apps::parseMineStatus("pending") == apps::MineStatus::Pending);
  CHECK(apps::parseMineStatus("approved") == apps::MineStatus::Approved);
  CHECK(apps::parseMineStatus("private") == apps::MineStatus::Private);
  CHECK(apps::parseMineStatus("rejected") == apps::MineStatus::Rejected);
  CHECK(apps::parseMineStatus("Pending") == apps::MineStatus::Unknown);
  CHECK(apps::parseMineStatus("") == apps::MineStatus::Unknown);
  CHECK(apps::parseMineStatus(nullptr) == apps::MineStatus::Unknown);
}

// 轻应用 / 应用 (app-sdk/docs/development.md): the store tags by "runtime" only. "lua" is a 轻应用;
// ELF, ui.json and mcp.json-only tool panels, published or 我的应用, are 应用; built-ins carry no tag.
void kind() {
  const auto entry = [](const char* id, const char* extra, const char* file) {
    char text[512];
    std::snprintf(text, sizeof(text),
                  R"({"id":"%s","version":"1.0.0",%s"files":[{"path":"app.json","url":"/a","sha256":"%s","size":1},)"
                  R"({"path":"%s","url":"/b","sha256":"%s","size":1}]})",
                  id, extra, "0000000000000000000000000000000000000000000000000000000000000000", file,
                  "1111111111111111111111111111111111111111111111111111111111111111");
    return std::string(text);
  };
  const std::string json = "{\"items\":[" + entry("lua-one", R"("runtime":"lua","type":"light",)", "main.lua") + "," +
                           entry("elf-one", "", "app.elf") + "," + entry("ui-one", "", "ui.json") + "," +
                           entry("mcp-one", "", "mcp.json") + "," + entry("odd-case", R"("runtime":"LUA",)", "main.lua") +
                           "],\"mine\":[" + entry("my-lua", R"("runtime":"lua","status":"private",)", "main.lua") +
                           "," + entry("my-ui", R"("status":"pending",)", "ui.json") + "]}";
  apps::StoreListing listing;
  CHECK(parse(json, kFirmware, listing));
  CHECK(listing.apps.size() == 5 && listing.mine.size() == 2);
  const auto kindOf = [&](const apps::StoreCatalog& list, const char* id) {
    const apps::StoreApp* app = byId(list, id);
    CHECK(app != nullptr);
    return app ? apps::appKind(false, app->light) : apps::AppKind::None;
  };
  CHECK(kindOf(listing.apps, "lua-one") == apps::AppKind::Light);
  CHECK(kindOf(listing.apps, "elf-one") == apps::AppKind::Native);
  CHECK(kindOf(listing.apps, "ui-one") == apps::AppKind::Native);
  CHECK(kindOf(listing.apps, "mcp-one") == apps::AppKind::Native);
  CHECK(kindOf(listing.apps, "odd-case") == apps::AppKind::Native);  // "runtime" is matched exactly
  CHECK(kindOf(listing.mine, "my-lua") == apps::AppKind::Light);
  CHECK(kindOf(listing.mine, "my-ui") == apps::AppKind::Native);
  static_assert(apps::appKind(true, true) == apps::AppKind::None && apps::appKind(true, false) == apps::AppKind::None,
                "built-ins carry no tag");
}

// 微信读书's built-in package as a store entry (apps::parseBundled / appendBundled, used by
// fetchCatalog): the live 2.5.5 cloud lists no installable weread-skill, so after an uninstall
// the device offers its own copy; a cloud entry, when there is one, wins.
void bundled(const char* manifestPath) {
  const std::string manifest = readFile(manifestPath);
  JsonDocument doc;
  CHECK(!manifest.empty() && !deserializeJson(doc, manifest));
  apps::StoreApp app;
  CHECK(apps::parseBundled(doc.as<JsonVariantConst>(), "reading", 1234, app));
  CHECK_STR(str(app.id), "weread-skill");
  CHECK_STR(str(app.name), "微信读书");
  CHECK_STR(str(app.nameEn), "WeRead");
  CHECK_STR(str(app.version), std::string(doc["version"] | ""));
  CHECK_STR(str(app.category), "reading");
  CHECK(app.bundled && app.files.empty() && app.size == 1234 && !app.light && !app.mine);
  CHECK(str(app.features).find("\n") != std::string::npos && !app.description.empty());
  CHECK(apps::appKind(false, app.light) == apps::AppKind::Native);  // an 应用, not a 轻应用

  const std::string other =
      R"({"id":"notes","version":"1.0.0","files":[{"path":"app.json","url":"/a","sha256":)"
      R"("0000000000000000000000000000000000000000000000000000000000000000","size":1}]})";
  const std::string cloudWeread =
      R"({"id":"weread-skill","version":"1.2.0","files":[{"path":"app.json","url":"/w","sha256":)"
      R"("1111111111111111111111111111111111111111111111111111111111111111","size":1}]})";
  // The live catalog: no weread-skill. Listed once, after the published apps.
  {
    apps::StoreListing listing;
    CHECK(parse("{\"items\":[" + other + "]}", kFirmware, listing));
    apps::StoreApp copy = app, again = app;
    CHECK(apps::appendBundled(listing, std::move(copy)));
    CHECK(listing.apps.size() == 2 && str(listing.apps.back().id) == "weread-skill" && listing.apps.back().bundled);
    CHECK(!apps::appendBundled(listing, std::move(again)) && listing.apps.size() == 2);
  }
  // A cloud that lists an installable one: its entry (downloaded, maybe newer) wins.
  {
    apps::StoreListing listing;
    CHECK(parse("{\"items\":[" + other + "," + cloudWeread + "]}", kFirmware, listing));
    apps::StoreApp copy = app;
    CHECK(!apps::appendBundled(listing, std::move(copy)));
    CHECK(listing.apps.size() == 2 && !listing.apps[1].bundled && str(listing.apps[1].version) == "1.2.0");
  }
  // A manifest without a version or a valid id is no entry.
  {
    JsonDocument bad;
    CHECK(!deserializeJson(bad, R"({"id":"weread-skill"})"));
    apps::StoreApp none;
    CHECK(!apps::parseBundled(bad.as<JsonVariantConst>(), "reading", 1, none));
    CHECK(!deserializeJson(bad, R"({"id":"Bad_ID","version":"1.0.0"})"));
    CHECK(!apps::parseBundled(bad.as<JsonVariantConst>(), "reading", 1, none));
  }
}

}  // namespace

int main(int argc, char** argv) {
  const std::string which = argc > 1 ? argv[1] : "";
  if (which == "sample" && argc > 2)
    sample(argv[2]);
  else if (which == "no-mine")
    noMine();
  else if (which == "cap")
    cap();
  else if (which == "status")
    status();
  else if (which == "kind")
    kind();
  else if (which == "bundled" && argc > 2)
    bundled(argv[2]);
  else {
    std::fprintf(stderr, "usage: %s sample <catalog.json> | no-mine | cap | status\n", argv[0]);
    return 2;
  }
  return failures ? 1 : 0;
}
