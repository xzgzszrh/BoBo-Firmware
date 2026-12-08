#include "AppState.h"

#include <bobo/storage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>

#include "AppRegistry.h"
#include "mcp/McpService.h"
#include "util/PsramJson.h"

namespace apps {
namespace {
constexpr size_t kStateCap = 16 * 1024;
constexpr size_t kValueCap = 4 * 1024;
}  // namespace

bool loadState(const std::string& id, JsonDocument& state) {
  state.clear();
  state.to<JsonObject>();
  const std::string path = appFile(id, "state.json");
  std::string text;
  // No state yet is the normal case for a fresh app, not an error to log.
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::readFileToString("APPS", path, kStateCap, text)) return false;
  JsonDocument stored(psramJson());
  if (deserializeJson(stored, text)) {
    LOG_ERR("APPS", "%s: state.json is not valid JSON", id.c_str());
    return false;
  }
  for (JsonPairConst kv : stored["values"].as<JsonObjectConst>()) {
    bool ok = false;
    bool tooLong = false;
    const std::string value = obfuscation::deobfuscateFromBase64(kv.value() | "", kValueCap, &ok, &tooLong);
    if (ok) state[kv.key()] = value;
  }
  return true;
}

bool saveState(const std::string& id, const JsonDocument& state) {
  JsonDocument stored(psramJson());
  stored["v"] = 1;
  JsonObject values = stored["values"].to<JsonObject>();
  for (JsonPairConst kv : state.as<JsonObjectConst>()) {
    const char* value = kv.value() | "";
    if (value[0]) values[kv.key()] = obfuscation::obfuscateToBase64(value).c_str();
  }
  String text;
  serializeJson(stored, text);
  const std::string path = appFile(id, "state.json");
  const std::string tmp = path + ".tmp";
  if (!bobo::storage::ensureDirectoryExists(appDir(id).c_str()) || !bobo::storage::writeFile(tmp.c_str(), text) ||
      !bobo::storage::replaceFile(tmp.c_str(), path.c_str())) {
    LOG_ERR("APPS", "%s: state.json write failed", id.c_str());
    return false;
  }
  // `requires` and {{state.x}} in tool descriptions and remote headers
  // depend on it.
  mcp::invalidateCatalog();
  return true;
}

bool getState(const std::string& id, const char* key, std::string& value) {
  JsonDocument state(psramJson());
  loadState(id, state);
  const char* found = state[key] | "";
  value = found;
  return found[0] != '\0';
}

bool setState(const std::string& id, const char* key, const std::string& value) {
  JsonDocument state(psramJson());
  loadState(id, state);
  if (value.empty())
    state.remove(key);
  else
    state[key] = value;
  return saveState(id, state);
}

}  // namespace apps
