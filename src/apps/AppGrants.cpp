#include "AppGrants.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>
#include <bobo/storage.h>

#include <mutex>

#include "AppRegistry.h"
#include "AppEngines.h"
#include "util/PsramJson.h"

namespace apps::perms {
namespace {

constexpr size_t kManifestCap = 8 * 1024;

std::mutex offMutex;
OffTable offTable;
bool offLoaded = false;

void loadLocked() {
  if (offLoaded) return;
  offLoaded = true;
  JsonDocument doc(psramJson());
  if (!PersistableStoreBase::readDocFromFile(sdpaths::kAppPermsFile, doc)) return;  // none yet: all granted
  if (!offTable.fromJson(doc)) LOG_ERR("PERMS", "app-perms.json unreadable: every permission granted");
}

}  // namespace

uint32_t declared(const std::string& id) {
  if (!validId(id.c_str())) return 0;
  std::string text;
  if (!bobo::storage::readFileToString("PERMS", appFile(id, "app.json"), kManifestCap, text)) return 0;
  JsonDocument doc(psramJson());
  if (deserializeJson(doc, text)) return 0;
  Declared d;
  classify(doc["permissions"], d);
  return d.mask;
}

uint32_t switchedOff(const std::string& id) {
  std::lock_guard<std::mutex> lock(offMutex);
  loadLocked();
  return offTable.off(id);
}

uint32_t effectiveFor(const std::string& id) { return effective(declared(id), switchedOff(id)); }

bool setOn(const std::string& id, const uint32_t bit, const bool on) {
  std::lock_guard<std::mutex> lock(offMutex);
  loadLocked();
  const uint32_t before = offTable.off(id);
  const uint32_t after = on ? before & ~bit : before | bit;
  if (!offTable.set(id, after)) return true;
  if (bit & kReaderEngine) engines::invalidateCatalog();
  JsonDocument doc(psramJson());
  offTable.toJson(doc);
  const bool ok = PersistableStoreBase::writeDocToFile(sdpaths::kAppPermsFile, doc);
  LOG_INF("PERMS", "%s: %s %s%s", id.c_str(), name(bit), on ? "on" : "off", ok ? "" : " (not saved)");
  return ok;
}

StrId label(const uint32_t bit) {
  switch (bit) {
    case kReaderOpen:
      return StrId::STR_PERM_READER_OPEN;
    case kPlayback:
      return StrId::STR_PERM_PLAYBACK;
    case kButtons:
      return StrId::STR_PERM_BUTTONS;
    case kAlarm:
      return StrId::STR_PERM_ALARM;
    case kHaptic:
      return StrId::STR_PERM_HAPTIC;
    case kReaderEngine:
      return StrId::STR_PERM_READER_ENGINE;
    case kReadingStats:
      return StrId::STR_PERM_READING_STATS;
    case kHomeBooks:
      return StrId::STR_PERM_HOME_BOOKS;
    default:
      return StrId::STR_NONE_OPT;
  }
}

void describe(const Declared& declared, std::vector<std::string>& lines) {
  for (int i = 0; i < kCount; ++i)
    if (declared.mask & table()[i].bit) lines.emplace_back(I18N.get(label(table()[i].bit)));
  for (const auto& t : declared.text) lines.push_back(t);
}

}  // namespace apps::perms
