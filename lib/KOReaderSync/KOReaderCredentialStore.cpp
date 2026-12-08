#include "KOReaderCredentialStore.h"

#include <Logging.h>
#include <MD5Builder.h>
#include <ObfuscationUtils.h>
#include <esp_mac.h>

#include <cctype>
#include <cstdio>
#include <cstring>

namespace {
// 1: CrossPoint before the default server changed (an empty URL meant
// sync.koreader.rocks). 2: CrossPoint with the plaintext password kept.
// 3: only the kosync key, plus device name, auto sync and conflict policy.
constexpr uint8_t CONFIG_VERSION = 3;

std::string md5Hex(const std::string& text) {
  MD5Builder md5;
  md5.begin();
  md5.add(text.c_str());
  md5.calculate();
  return md5.toString().c_str();
}

bool isKey(const std::string& key) {
  if (key.size() != 32) return false;
  for (const char c : key) {
    if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

std::string clipped(const char* value, const size_t max) {
  std::string s = value ? value : "";
  if (s.size() > max) s.resize(max);
  return s;
}
}  // namespace

void KOReaderCredentialStore::toJson(JsonDocument& doc) const {
  doc["cfgVersion"] = CONFIG_VERSION;
  doc["username"] = username.c_str();
  doc["key_obf"] = obfuscation::obfuscateToBase64(userKey);
  doc["serverUrl"] = serverUrl.c_str();
  doc["deviceName"] = deviceName.c_str();
  doc["matchMethod"] = static_cast<uint8_t>(matchMethod);
  doc["conflict"] = static_cast<uint8_t>(conflictPolicy);
  doc["autoSync"] = autoSync;
}

bool KOReaderCredentialStore::fromJson(JsonVariantConst doc) {
  const uint8_t cfgVersion = doc["cfgVersion"] | static_cast<uint8_t>(1);
  bool needsResave = cfgVersion < CONFIG_VERSION;

  username = clipped(doc["username"] | "", MAX_USERNAME);
  userKey.clear();
  const char* keyObf = doc["key_obf"] | "";
  if (keyObf[0]) {
    bool ok = false;
    bool tooLong = false;
    std::string key = obfuscation::deobfuscateFromBase64(keyObf, 64, &ok, &tooLong);
    if (ok && isKey(key)) {
      userKey = std::move(key);
    } else {
      LOG_ERR("KRS", "Stored sync key unreadable; sign in again");
    }
  } else {
    // Older firmware kept the password itself: keep only its key.
    bool resave = false;
    const std::string password = extractPassword(doc, resave);
    if (!password.empty()) {
      userKey = md5Hex(password);
      needsResave = true;
    }
  }

  serverUrl = clipped(doc["serverUrl"] | "", MAX_URL);
  // Before config 2 an empty URL synced with sync.koreader.rocks: keep that
  // server for an account that was in use.
  if (cfgVersion < 2 && serverUrl.empty() && hasCredentials()) serverUrl = KOREADER_SERVER_URL;
  deviceName = clipped(doc["deviceName"] | "", MAX_DEVICE_NAME);

  const uint8_t method = doc["matchMethod"] | static_cast<uint8_t>(0);
  matchMethod = method <= static_cast<uint8_t>(DocumentMatchMethod::BINARY) ? static_cast<DocumentMatchMethod>(method)
                                                                             : DocumentMatchMethod::FILENAME;
  const uint8_t policy = doc["conflict"] | static_cast<uint8_t>(0);
  conflictPolicy = policy <= static_cast<uint8_t>(KOReaderConflictPolicy::LOCAL)
                       ? static_cast<KOReaderConflictPolicy>(policy)
                       : KOReaderConflictPolicy::ASK;
  autoSync = doc["autoSync"] | true;

  if (needsResave) requestResave();
  return true;
}

void KOReaderCredentialStore::ensureLoaded() {
  if (loaded) return;
  loaded = true;
  loadFromFile();
}

void KOReaderCredentialStore::setUsername(const std::string& user) { username = user.substr(0, MAX_USERNAME); }

void KOReaderCredentialStore::setPassword(const std::string& password) {
  userKey = password.empty() ? std::string() : md5Hex(password);
}

void KOReaderCredentialStore::setServerUrl(const std::string& url) {
  serverUrl = url.substr(0, MAX_URL);
  while (!serverUrl.empty() && (serverUrl.back() == '/' || serverUrl.back() == ' ')) serverUrl.pop_back();
  if (serverUrl == DEFAULT_SERVER_URL) serverUrl.clear();
}

KOReaderServer KOReaderCredentialStore::getServerKind() const {
  if (serverUrl.empty()) return KOReaderServer::CROSSPOINT;
  if (serverUrl == KOREADER_SERVER_URL || serverUrl == "https://sync.koreader.rocks") return KOReaderServer::KOREADER;
  return KOReaderServer::CUSTOM;
}

std::string KOReaderCredentialStore::getBaseUrl() const {
  std::string url = serverUrl.empty()                            ? std::string(DEFAULT_SERVER_URL)
                    : serverUrl.find("://") == std::string::npos ? "http://" + serverUrl
                                                                 : serverUrl;
  while (!url.empty() && url.back() == '/') url.pop_back();
  return url;
}

void KOReaderCredentialStore::setDeviceName(const std::string& name) {
  deviceName = name.substr(0, MAX_DEVICE_NAME);
}

std::string KOReaderCredentialStore::getDeviceName() const {
  return deviceName.empty() ? std::string(DEFAULT_DEVICE_NAME) : deviceName;
}

std::string KOReaderCredentialStore::getDeviceId() {
  uint8_t mac[6] = {};
  esp_efuse_mac_get_default(mac);
  char text[24];
  snprintf(text, sizeof(text), "bobo-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  std::string id = md5Hex(text);
  for (char& c : id) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return id;
}

KOReaderAccount KOReaderCredentialStore::account() const {
  KOReaderAccount a;
  a.baseUrl = getBaseUrl();
  a.username = username;
  a.key = userKey;
  a.deviceName = getDeviceName();
  a.deviceId = getDeviceId();
  return a;
}
