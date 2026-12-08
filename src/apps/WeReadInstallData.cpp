#include "WeReadInstallData.h"

#if !defined(BOBO_LITE) || !BOBO_LITE
#include <ArduinoJson.h>
#include <Memory.h>
#include <WeReadStore.h>
#include <bobo/storage.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "AppRegistry.h"
#include "ReaderEngines.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "RecentBooksStore.h"
#include "WeReadInstall.h"
#include "activities/reader/WeReadStreamer.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadDownloads.h"
#include "activities/weread/WeReadJobRunner.h"
#include "activities/weread/WeReadReadingSync.h"
#include "util/PsramJson.h"

namespace weread::data {
namespace fs = bobo::storage;
namespace {
// The bounded recent list and resume target, not a vector proportional to the size of a shelf.
struct Reference { std::string path; bool owned; };
std::vector<Reference> refs;
void consider(const char* path) {
  if (*path && std::none_of(refs.begin(), refs.end(), [&](const Reference& r) { return r.path == path; }))
    refs.push_back({path, false});
}
bool owned(const char* path) {
  return std::any_of(refs.begin(), refs.end(), [&](const Reference& r) { return r.owned && r.path == path; });
}
}  // namespace

bool packageValid(const std::string& dir) {
  std::string text;
  JsonDocument doc(psramJson());
  if (!fs::readFileToString("WRINST", dir + "/app.json", 8 * 1024, text) || deserializeJson(doc, text) ||
      strcmp(doc["id"] | "", kPackageId) || strcmp(doc["mcp"] | "", "mcp.json") || (doc["cloud_only"] | false) ||
      (doc["api"] | 1) > apps::kApiLevel || (doc["runtime"] | "")[0]) return false;
  std::string why;
  if (!apps::manifest::check(doc, why)) return false;
  doc.clear();
  // Parse into PSRAM; only keep names. A truncated/empty tools file is not a complete package.
  JsonDocument filter;
  filter["prefix"] = true;
  filter["tools"][0]["name"] = true;
  if (!fs::readFileToString("WRINST", dir + "/mcp.json", 32 * 1024, text) ||
      deserializeJson(doc, text, DeserializationOption::Filter(filter)) || strcmp(doc["prefix"] | "", "weread"))
    return false;
  JsonArrayConst tools = doc["tools"].as<JsonArrayConst>();
  if (!tools.size()) return false;
  for (JsonVariantConst t : tools) if (!(t["name"] | "")[0]) return false;
  return true;
}

bool signedIn() {
  // The store validates the actual persisted web/native session (including the two old JSON
  // locations). A disclaimer, Skill key, public recommendations or just a directory is NOT login.
  WeReadStore::Session s;
  const bool ok = WeReadStore::loadSession(s) || WeReadStore::loadSession(s, true);
  s.clear();
  return ok;
}

bool downloaded(const std::string& path, const char* privateId) {
  // Today's private descriptor is also produced for streaming. Require a complete download,
  // not just the descriptor, TOC or download.pending. The older public format was an EPUB.
  return (!privateId || WeReadStore::isBookComplete(privateId)) && WeReadStore::looksLikeZip(path);
}

bool quiesce() {
  WeReadDownloads::cancelAll();
  WeReadStreamer::stop(true);
  auto& background = WeReadBackground::instance();
  if (background.busy()) {
    // Do not cancel unrelated local covers, but wait for that SD worker to drain too.
    if (background.activeJob() != WeReadBackground::Job::LocalCovers) background.cancelNetwork();
    return false;  // cooperative cancellation: it may still hold a session/file
  }
  const auto jobs = WeReadJobRunner::diagnostics();
  if (jobs.active || jobs.queued || jobs.reserved || WeReadStreamer::workerRunning() ||
      !WeReadReadingSync::discardForUninstall()) return false;

  refs.clear();
  refs.reserve(RecentBooksStore::MAX_RECENT_BOOKS + 1);
  return RECENT_BOOKS.editStoredFields([](JsonDocument& doc) {
    for (JsonObjectConst b : doc["books"].as<JsonArrayConst>()) consider(b["path"] | "");
    return false;
  }, [](JsonDocument&) {}) && APP_STATE.editStoredFields([](JsonDocument& doc) {
    consider(APP_STATE.openEpubPath.c_str());
    consider(doc["openEpubPath"] | "");
    return false;
  }, [](JsonDocument&) {});
}

bool visitReferences(bool (*visit)(const std::string&)) {
  for (const auto& ref : refs) if (!visit(ref.path)) return false;
  return true;
}

bool forgetBook(const std::string& path) {
  for (auto& ref : refs) if (ref.path == path) ref.owned = true;
  return true;
}

bool clearAccount() {
  if (!WeReadStore::clearSession()) return false;  // also invalidates the in-RAM cookie
  if (!RECENT_BOOKS.editStoredFields([](JsonDocument& doc) {
    auto books = doc["books"].as<JsonArray>();
    const auto count = books.size();
    for (size_t i = count; i; --i) if (owned(books[i - 1]["path"] | "")) books.remove(i - 1);
    return count != books.size();
  }, [](JsonDocument& doc) { RECENT_BOOKS.fromJson(doc.as<JsonVariantConst>()); })) return false;
  if (!APP_STATE.editStoredFields([](JsonDocument& doc) {
    if (!owned(doc["openEpubPath"] | "")) return false;
    doc["openEpubPath"] = "";
    doc["lastSleepFromReader"] = false;
    doc["readerActivityLoadCount"] = 0;
    return true;
  }, [](JsonDocument&) {
    if (owned(APP_STATE.openEpubPath.c_str())) {
      APP_STATE.openEpubPath.clear(); APP_STATE.lastSleepFromReader = false; APP_STATE.readerActivityLoadCount = 0;
    }
  })) return false;
  // Erase ONLY WeRead's old local credentials/consents/preferences. Never change BoBo's
  // binding, Wi-Fi, KOReader, account-wide reading statistics, bookmarks or cloud connections.
  if (!SETTINGS.editStoredFields([](JsonDocument& doc) {
    bool changed = false;
    for (const char* key : {"wereadApiKey", "wereadKeyMove", "wereadKeyRetryAt", "wereadAutoSync", "wereadSyncInterval",
                            "wereadNetworkMode", "wereadReadingTimeSync", "wereadSyncScope"}) {
      if (doc.as<JsonObjectConst>()[key].isUnbound()) continue;
      doc.remove(key); changed = true;
    }
    return changed;
  }, [](JsonDocument&) {
    memset(SETTINGS.wereadLegacyKey, 0, sizeof(SETTINGS.wereadLegacyKey));
    SETTINGS.wereadKeyMove = 0; SETTINGS.wereadKeyRetryAt = 0; SETTINGS.wereadAutoSync = 1;
    SETTINGS.wereadReadingTimeSync = false; SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
    SETTINGS.wereadSyncScope = CrossPointSettings::WEREAD_SYNC_SCOPE_ALL;
  })) return false;
  refs.clear();
  return true;
}
}  // namespace weread::data
#endif
