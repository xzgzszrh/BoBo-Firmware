// All storage, Wi-Fi, scheduling and transport are in memory. cloud.inc contains the production methods.
#include "network/BoBoCloud.h"
#include "network/BoBoCloudOrigin.h"
#include <algorithm>
#include <cassert>
#include <map>
#include <mutex>

namespace fake {
using Fields = std::map<std::string, std::string>;
std::map<std::string, Fields> nvs;
int opens, leases, jobs, reports, radioChecks, requests, downloads;
std::string dir, sentUrl, sentAuth;
}
namespace bobo::storage::kv {
struct Store {
  std::string ns;
  bool begin(const char* name, bool readOnly) {
    ++fake::opens;
    assert(bobocloud::origin::configured && std::string(name) == BOBO_CLOUD_KV_NAMESPACE);
    ns = name;
    return !readOnly || fake::nvs.count(ns);
  }
  std::string getString(const char* k, const char* def) { return fake::nvs[ns].count(k) ? fake::nvs[ns][k] : def; }
  bool getBool(const char* k, bool def) { return getString(k, def ? "1" : "0") == "1"; }
  void putString(const char* k, const char* v) { fake::nvs[ns][k] = v; }
  void putBool(const char* k, bool v) { putString(k, v ? "1" : "0"); }
  void end() {}
};
}
namespace bobo::storage {
bool ensureDirectoryExists(const char*) { return true; }
}
namespace ui::CoverService {
std::string cachedCoverPath(const std::string& dir) { assert(dir == fake::dir); return "cover"; }
bool downloadImage(const std::string& dir, const std::string&, bool, std::nullptr_t, bool) {
  fake::dir = dir;
  ++fake::downloads;
  return true;
}
}
namespace bobo::time {
uint32_t millis() { return 10000; }
}
namespace bobo::net {
struct Lease {
  Lease() { ++fake::leases; }
  bool wait(unsigned, const std::atomic<bool>* = nullptr) { return true; }
};
bool online() { ++fake::radioChecks; return false; }
bool due(uint32_t, uint32_t) { return true; }
bool backgroundAllowed() { return true; }
bool tryJob(uint32_t) { return true; }
void keepWindow() {}
namespace https {
struct Header { std::string name, value; };
bool stream(const char*, const std::string& url, const std::vector<Header>& headers, const std::string&, int,
            const std::function<bool(const uint8_t*, size_t)>&, std::nullptr_t, int& status) {
  ++fake::requests;
  fake::sentUrl = url;
  fake::sentAuth = headers.empty() ? "" : headers.at(0).value;
  status = 200;
  return true;
}
}
}
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
namespace bobocloud {
std::mutex stateMutex, netMutex, xiaozhiMutex;
Status state;
std::string token, xiaozhiCode;
bool tokenLoaded = false, bootReported = false;
std::atomic<bool> workerRunning{}, busy{}, reportSoon{}, forceReport{};
uint32_t heartbeatSeconds = 600;
constexpr unsigned WINDOW_MS = 840000, WINDOW_RETRY_MS = 300000, WORKER_STACK = 1024;
constexpr unsigned CONNECT_SETTLE_MS = 3000, WIFI_WAIT_MS = 15000, APP_LOCK_WAIT_MS = 20000;
unsigned carriedCheckinMs() { return 0; }
unsigned carriedWindowMs() { return 0; }
struct WeReadStreamer { static bool networkBusy() { return false; } };
void noteWindowRtc() {}
void startWorker() { ++fake::jobs; }
bool checkinLocked(const char*) { ++fake::reports; return true; }
bool lockWithin(std::unique_lock<std::mutex>&, uint32_t, const std::atomic<bool>*) { return true; }
#include "cloud.inc"
}

int main(int argc, char** argv) {
  using namespace bobocloud;
  using namespace fake;
  assert(argc == 2);
  const std::string role = argv[1];
  const Fields old = {{"bound", "1"}, {"token", "legacy-fixture"}, {"owner", "Old"}, {"ownerId", "old"}};
  nvs["bobo"] = old;
  std::string ws = "stale", auth = "stale", legacy = "stale";
  setXiaozhiActivation("fixture");
  tick();
  if (role == "off") {
    assert(!jobs && !radioChecks && !reportSoon && !forceReport && xiaozhiCode.empty());
    assert(!checkin("boot") && !reports);
    assert(!status().bound && !status().registered && authorization().empty() && accountKey(&legacy).empty() && legacy.empty());
    assert(accountUrl().empty() && !aiGateway(ws, auth) && ws.empty() && auth.empty());
    saveToken("unused"); saveAccount({}); refreshAvatar("unused");
    assert(posterDownload("https://external.example.test/a", {}, 1, nullptr) == -1);
    assert(!opens && !leases && !requests && !downloads && origin::avatarCacheDir().empty());
    assert(nvs.size() == 1 && nvs["bobo"] == old);
    return 0;
  }
  assert(jobs == 1 && checkin("boot") && reports == 1);
  if (role == "original") {
    assert(authorization() == "Bearer legacy-fixture" && status().ownerName == "Old" && accountKey() == "id:old");
  } else {
    assert(role == "selfhost" && !status().registered && !status().bound && status().ownerId.empty() && authorization().empty());
  }
  Status current;
  current.bound = true;
  current.ownerId = "new";
  saveAccount(current); saveToken("new-fixture");
  token.clear(); tokenLoaded = false; state = {};  // restart from the fake NVS
  assert(status().bound && status().ownerId == "new" && authorization() == "Bearer new-fixture");
  assert(aiGateway(ws, auth) && ws == std::string("wss://") + std::string(BOBO_CLOUD_URL).substr(8) + "/api/ai/v1/realtime" && auth == authorization());
  assert(accountUrl() == std::string(BOBO_CLOUD_URL) + "/account");
  refreshAvatar("fixture-avatar"); refreshAvatar("fixture-avatar");
  assert(downloads == 1 && dir == std::string(sdpaths::kAvatarDir) + (role == "original" ? "" : "-testtenant"));
  assert(posterDownload("/poster", {}, 1, nullptr) == 200 && sentAuth == auth && sentUrl == std::string(BOBO_CLOUD_URL) + "/poster");
  assert(posterDownload("https://other.example.test:443/poster", {}, 1, nullptr) == 200 && sentAuth.empty());
  if (role == "selfhost") assert(nvs["bobo"] == old);
}
