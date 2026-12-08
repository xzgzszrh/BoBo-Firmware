#pragma once
#include <cstdint>
#include <memory>
#include <string>

#include "KOReaderCredentialStore.h"

namespace freeink {
class SecureHttpClient;
}

// One kosync progress record.
struct KOReaderProgress {
  std::string document;  // document id
  std::string progress;  // KOReader XPointer (reflowable books)
  float percentage = 0.0f;
  std::string device;
  std::string deviceId;
  uint32_t timestamp = 0;  // server time of the upload; 0 when the server gives none
};

// HTTP client for the KOReader sync (kosync) API:
//   POST /users/create        {"username", "password": key}  201 / 402 taken
//   GET  /users/auth          200 / 401
//   GET  /syncs/progress/:doc 200 record ({} or 404 when there is none)
//   PUT  /syncs/progress      {"document","progress","percentage","device","device_id"}
// Authenticated calls send x-auth-user and x-auth-key (MD5 of the password).
//
// One object per job: requests to the same server share one kept-alive TLS
// connection, closed when the object goes. Blocking: use it from a worker
// task only; the caller gates on Wi-Fi and free heap.
class KOReaderSyncClient {
 public:
  enum Error : uint8_t {
    OK = 0,
    NO_CREDENTIALS,
    NETWORK_ERROR,
    AUTH_FAILED,
    SERVER_ERROR,
    JSON_ERROR,
    NOT_FOUND,
    LOW_MEMORY,
    USER_EXISTS,
  };

  explicit KOReaderSyncClient(KOReaderAccount account);
  ~KOReaderSyncClient();
  KOReaderSyncClient(const KOReaderSyncClient&) = delete;
  KOReaderSyncClient& operator=(const KOReaderSyncClient&) = delete;

  Error authenticate();
  Error createUser();
  Error getProgress(const std::string& document, KOReaderProgress& out);
  // device / device_id come from the account. `timestamp` (optional) receives
  // the server's time of the stored record when the answer has one, else 0.
  Error updateProgress(const KOReaderProgress& progress, uint32_t* timestamp = nullptr);

  // HTTP status of the last request; -1 when none arrived.
  int lastHttpCode() const { return lastHttp_; }

  // Short English name for logs and serial output.
  static const char* errorName(Error error);

 private:
  int send(const char* method, const std::string& path, const std::string& body, bool authenticated,
           std::string& out);
  Error transportError(int status) const;

  KOReaderAccount account_;
  std::unique_ptr<freeink::SecureHttpClient> http_;
  int lastHttp_ = -1;
};
