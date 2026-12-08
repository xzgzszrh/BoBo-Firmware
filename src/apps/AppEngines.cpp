#include "AppEngines.h"

#include <ArduinoJson.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <bobo/storage.h>
#include <algorithm>
#include <atomic>

#include "ElfHost.h"
#include "network/ProtectedPaths.h"

#include "AppGrants.h"
#include "AppRegistry.h"
#include "util/PsramJson.h"

namespace apps::engines {
namespace {

std::atomic<uint32_t> revision{1};
Choices choices;
bool loaded = false;

Choices& loadChoices() {
  if (!loaded) {
    loaded = true;
    JsonDocument doc(psramJson());
    if (PersistableStoreBase::readDocFromFile(sdpaths::kReaderEnginesFile, doc) && !choices.fromJson(doc))
      LOG_ERR("ENGINE", "reader-engines.json unreadable: using format defaults");
  }
  return choices;
}

bool saveChoices() {
  JsonDocument doc(psramJson());
  choices.toJson(doc);
  return PersistableStoreBase::writeDocToFile(sdpaths::kReaderEnginesFile, doc);
}

}  // namespace

std::vector<Candidate> installed() {
  std::vector<Candidate> out;
  for (const AppInfo& app : registry().list()) {
    if (!app.installed() || app.readerFormats.empty()) continue;
    Candidate e;
    e.appId = app.id;
    e.label = app.readerName.empty() ? std::string(app.label()) : app.readerName;
    e.formats = app.readerFormats;
    e.usable = app.runnable() && app.api >= 8 &&
               (perms::effective(app.permissions, perms::switchedOff(app.id)) & perms::kReaderEngine);
    out.push_back(std::move(e));
  }
  return out;
}

uint32_t catalogRevision() { return revision.load(); }
void invalidateCatalog() { revision.fetch_add(1); }

FormatMask installedExtraFormats() {
  static uint32_t sampledAt = 0;
  static FormatMask result = 0;
  const auto now = catalogRevision();
  if (sampledAt == now) return result;
  sampledAt = now;
  result = 0;
  for (const auto& c : installed())
    if (c.usable)
      for (const auto& f : c.formats)
        if (engineOnly(f)) result |= formatBit(f);
  return result;
}

bool publicBookPath(const std::string& path) {
  std::string canonical;
  return elfhost::cardPath(path.c_str(), canonical) && !protectedpaths::isSensitivePath(canonical.c_str());
}

bool engineBookFile(const std::string& path) {
  if (!publicBookPath(path)) return false;
  auto file = bobo::storage::open(path.c_str());
  return file && !file.isDirectory();
}

bool hasEngineForFile(const std::string& path) {
  const auto format = formatOf(path);
  if (!formatBit(format) || !engineBookFile(path)) return false;
  for (const auto& c : installed())
    if (c.usable && c.handles(format)) return true;
  return false;
}

std::string choiceFor(const std::string& format) { return loadChoices().get(format); }

bool setChoice(const std::string& format, const std::string& appId) {
  if (!appId.empty()) {
    const auto live = installed();  // The chooser may outlive a grant or an installation.
    if (std::none_of(live.begin(), live.end(), [&](const auto& c) {
          return c.appId == appId && c.usable && c.handles(format);
        })) return false;
  }
  const auto before = choiceFor(format);
  if (!choices.set(format, appId)) return true;
  if (!saveChoices()) {
    choices.set(format, before);
    return false;
  }
  LOG_INF("ENGINE", "%s -> %s", format.c_str(), appId.empty() ? "default" : appId.c_str());
  return true;
}

void forgetApp(const std::string& appId) {
  if (loadChoices().forgetApp(appId)) saveChoices();
}

}  // namespace apps::engines
