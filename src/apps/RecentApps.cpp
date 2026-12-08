#include "RecentApps.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <bobo/time.h>
namespace apps::recent {
namespace {

constexpr const char* kPath = sdpaths::kRecentAppsFile;
// A change is written once no other launch followed it for this long.
constexpr uint32_t kSaveDelayMs = 3000;

// 8 x 49 bytes of .bss: fixed, so launches never churn the heap.
std::mutex mutex;
char ids[kMax][kIdCap] = {};
size_t count = 0;
bool loaded = false;
bool dirty = false;
uint32_t dirtyAt = 0;

// Under the mutex.
void load() {
  loaded = true;
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(kPath, doc)) return;
  for (JsonVariantConst v : doc["ids"].as<JsonArrayConst>()) {
    const char* id = v | "";
    if (!id[0] || strlen(id) >= kIdCap || count >= kMax) continue;
    snprintf(ids[count++], kIdCap, "%s", id);
  }
}

}  // namespace

void touch(const char* id) {
  if (!id || !id[0] || strlen(id) >= kIdCap) return;
  std::lock_guard<std::mutex> lock(mutex);
  if (!loaded) load();
  if (count > 0 && strcmp(ids[0], id) == 0) return;
  size_t at = count;
  for (size_t i = 0; i < count; ++i)
    if (strcmp(ids[i], id) == 0) at = i;
  if (at == count) at = count < kMax ? count++ : kMax - 1;  // new: the oldest falls off when full
  for (size_t i = at; i > 0; --i) memcpy(ids[i], ids[i - 1], kIdCap);
  snprintf(ids[0], kIdCap, "%s", id);
  dirty = true;
  dirtyAt = bobo::time::millis();
}

bool at(const size_t index, char (&out)[kIdCap]) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!loaded) load();
  if (index >= count) return false;
  memcpy(out, ids[index], kIdCap);
  return true;
}

void tick() {
  JsonDocument doc;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (!dirty || bobo::time::millis() - dirtyAt < kSaveDelayMs) return;
    dirty = false;
    JsonArray array = doc["ids"].to<JsonArray>();
    for (size_t i = 0; i < count; ++i) array.add(ids[i]);
  }
  if (!PersistableStoreBase::writeDocToFile(kPath, doc)) LOG_ERR("APPS", "recent apps: save failed");
}

}  // namespace apps::recent
