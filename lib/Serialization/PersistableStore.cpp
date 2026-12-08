#include "PersistableStore.h"

#include <bobo/storage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>
#include <SdPaths.h>

#include <cstring>
#include <limits>

bool PersistableStoreBase::writeDocToFile(const char* path, const JsonDocument& doc) {
  bobo::storage::mkdir(sdpaths::kDataDir);
  String json;
  serializeJson(doc, json);
  if (!bobo::storage::writeFile(path, json)) {
    LOG_ERR("PERSIST", "Failed to write %s", path);
    return false;
  }
  return true;
}

bool PersistableStoreBase::fieldEditFileExists(const char* path) { return bobo::storage::exists(path); }

bool PersistableStoreBase::recoverFieldEdit(const char* path) {
  const std::string bak = std::string(path) + ".wr-prev", tmp = std::string(path) + ".wr-new";
  if (bobo::storage::exists(bak.c_str()) &&
      !(bobo::storage::exists(path) ? bobo::storage::remove(bak.c_str()) : bobo::storage::rename(bak.c_str(), path)))
    return false;
  return !bobo::storage::exists(tmp.c_str()) || bobo::storage::remove(tmp.c_str());
}

bool PersistableStoreBase::writeFieldEdit(const char* path, const JsonDocument& doc, bool& cleaned) {
  const std::string bak = std::string(path) + ".wr-prev", tmp = std::string(path) + ".wr-new";
  String text;
  const size_t size = measureJson(doc);
  if (!size || doc.overflowed() || serializeJson(doc, text) != size || text.length() != size) return false;
  bobo::storage::File f;
  if (!bobo::storage::openFileForWrite("PERSIST", tmp, f) || f.write(text.c_str(), size) != size || !f.close()) return false;
  const bool had = bobo::storage::exists(path);
  if (had && !bobo::storage::rename(path, bak.c_str())) return false;
  if (!bobo::storage::rename(tmp.c_str(), path)) {
    if (had) bobo::storage::rename(bak.c_str(), path);
    return false;
  }
  cleaned = !had || bobo::storage::remove(bak.c_str());
  return true;
}

bool PersistableStoreBase::readDocFromFile(const char* path, JsonDocument& doc) {
  if (!bobo::storage::exists(path)) {
    return false;  // Expected on first boot — not an error.
  }
  String json = bobo::storage::readFile(path);
  if (json.isEmpty()) {
    LOG_ERR("PERSIST", "Failed to read %s (empty)", path);
    return false;
  }
  auto error = deserializeJson(doc, json);
  if (error) {
    LOG_ERR("PERSIST", "JSON parse error in %s: %s", path, error.c_str());
    return false;
  }
  return true;
}

std::string PersistableStoreBase::extractPassword(JsonVariantConst doc, bool& needsResave) {
  bool valid = false;
  return extractPassword(doc, needsResave, std::numeric_limits<size_t>::max(), valid);
}

std::string PersistableStoreBase::extractPassword(JsonVariantConst doc, bool& needsResave, const size_t maxLength,
                                                  bool& valid) {
  valid = true;
  bool ok = false;
  bool tooLong = false;
  std::string pass = obfuscation::deobfuscateFromBase64(doc["password_obf"] | "", maxLength, &ok, &tooLong);
  if (tooLong) {
    valid = false;
    return "";
  }
  if (!ok) {
    // Deobfuscation failed — fall back to legacy plaintext password.
    const char* legacyPassword = doc["password"] | "";
    const size_t legacyLength = strlen(legacyPassword);
    if (legacyLength > maxLength) {
      valid = false;
      return "";
    }
    pass.assign(legacyPassword, legacyLength);
    if (!pass.empty()) needsResave = true;
  }
  // A successfully decoded empty string is a legitimate value; preserve as-is.
  return pass;
}
