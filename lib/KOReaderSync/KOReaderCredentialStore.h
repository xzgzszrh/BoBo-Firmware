#pragma once
#include <ArduinoJson.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <cstdint>
#include <string>

// How a book is matched with its record on the sync server.
enum class DocumentMatchMethod : uint8_t {
  FILENAME = 0,  // MD5 of the file name: survives copies whose bytes differ
  BINARY = 1,    // KOReader's partial MD5 of the content: survives renames
};

// 冲突时: the choice when both sides moved, or the page turned since the book
// opened (the cases the reader would otherwise ask about).
enum class KOReaderConflictPolicy : uint8_t { ASK = 0, CLOUD = 1, LOCAL = 2 };

// The sync server row: the CrossPoint server (default), KOReader's official
// one, or any URL.
enum class KOReaderServer : uint8_t { CROSSPOINT = 0, KOREADER = 1, CUSTOM = 2 };

// One request's credentials and identity, copied on the main task so the sync
// worker never reads the store while the settings page edits it.
struct KOReaderAccount {
  std::string baseUrl;  // scheme://host[:port], no trailing slash
  std::string username;
  std::string key;  // x-auth-key: MD5 hex of the password
  std::string deviceName;
  std::string deviceId;
};

// KOReader sync settings on the SD card (/.bobo/koreader.json). The
// password itself is never stored: only the kosync key (its MD5, which is
// what the protocol sends), XOR-obfuscated with the eFuse MAC and base64
// encoded. Configs from older firmware that kept the password are converted
// on load.
class KOReaderCredentialStore : public PersistableStore<KOReaderCredentialStore> {
 private:
  std::string username;
  std::string userKey;
  std::string serverUrl;  // empty = the CrossPoint server
  std::string deviceName;
  DocumentMatchMethod matchMethod = DocumentMatchMethod::FILENAME;
  KOReaderConflictPolicy conflictPolicy = KOReaderConflictPolicy::ASK;
  bool autoSync = true;
  bool loaded = false;

  KOReaderCredentialStore() = default;
  ~KOReaderCredentialStore() = default;

  friend class PersistableStore<KOReaderCredentialStore>;

 public:
  static constexpr const char* DEFAULT_SERVER_URL = "https://sync.crosspointreader.com";
  static constexpr const char* KOREADER_SERVER_URL = "https://sync.koreader.rocks:443";
  static constexpr const char* DEFAULT_DEVICE_NAME = "BoBo";
  static constexpr size_t MAX_USERNAME = 64;
  static constexpr size_t MAX_URL = 160;
  static constexpr size_t MAX_DEVICE_NAME = 32;

  static const char* getFilePath() { return sdpaths::kKoreaderFile; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);
  // Loads the file once; later calls are free.
  void ensureLoaded();

  void setUsername(const std::string& user);
  const std::string& getUsername() const { return username; }
  // Keeps only MD5(password); an empty password clears the key.
  void setPassword(const std::string& password);
  const std::string& getUserKey() const { return userKey; }
  bool hasCredentials() const { return !username.empty() && !userKey.empty(); }

  void setServerUrl(const std::string& url);
  const std::string& getServerUrl() const { return serverUrl; }
  KOReaderServer getServerKind() const;
  // scheme://host[:port] for the API paths; a URL without a scheme is http
  // (local servers rarely have certificates).
  std::string getBaseUrl() const;

  void setDeviceName(const std::string& name);
  // The configured name, or DEFAULT_DEVICE_NAME.
  std::string getDeviceName() const;
  // Stable per-device id (kosync device_id): MD5 of the eFuse MAC, upper hex.
  static std::string getDeviceId();

  void setMatchMethod(DocumentMatchMethod method) { matchMethod = method; }
  DocumentMatchMethod getMatchMethod() const { return matchMethod; }
  void setConflictPolicy(KOReaderConflictPolicy policy) { conflictPolicy = policy; }
  KOReaderConflictPolicy getConflictPolicy() const { return conflictPolicy; }
  void setAutoSync(bool enabled) { autoSync = enabled; }
  bool getAutoSync() const { return autoSync; }

  KOReaderAccount account() const;
};

#define KOREADER_STORE KOReaderCredentialStore::getInstance()
