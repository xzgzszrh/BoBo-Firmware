#include <ArduinoJson.h>
#include <Logging.h>
#include <NetworkStartup.h>

constexpr uint32_t RETRY_MS = 15000, APP_LOCK_WAIT_MS = 20000;
constexpr int MAX_ATTEMPTS = 5, PLANNER_TIMEOUT_MS = 20000;
std::mutex netMutex, stateMutex;
struct State {
  bool lastCheckinOk = false;
  uint32_t lastCheckinMs = 0;
} state;
std::atomic<bool> busy{false}, forceReport{false}, workerRunning{true};
bool bootReported = false;
struct WeReadStreamer {
  static bool networkBusy() { return false; }
};
bool heapOk() { return true; }
int checkins = 0, appCalls = 0, nextStatus = 200;
bool refreshSucceeds = false;
bool checkinLocked(const char*) {
  ++checkins;
  if (refreshSucceeds) nextStatus = 200;
  return refreshSucceeds;
}
std::string loadToken() { return "synthetic-token"; }
int appRequest(const char*, const std::string&, const std::string&, int, JsonDocument& out) {
  ++appCalls;
  out["status"] = nextStatus;
  return nextStatus;
}
namespace origin { constexpr bool configured = true; }  // The extracted methods target this suite's fake transport.
#include <CloudFunctions.inc>

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string test = argv[1];
  WiFi.currentMode = WIFI_STA;
  WiFi.currentStatus = WL_CONNECTED;
  if (test == "backoff") {
    int backoffs = 0;
    delayHook = [&](uint32_t ms) {
      if (ms != RETRY_MS) return;
      bool available = false;
      std::thread foreground([&] {
        available = netMutex.try_lock();
        if (available) netMutex.unlock();
      });
      foreground.join();
      assert(available);  // Execute the actual worker; inspect every failure delay.
      ++backoffs;
    };
    worker(nullptr);
    assert(backoffs == MAX_ATTEMPTS && checkins == MAX_ATTEMPTS && !workerRunning);
  } else if (test == "cancel") {
    std::atomic<bool> locked{false}, unlock{false}, cancelled{false};
    std::thread otherRequest([&] {
      std::lock_guard<std::mutex> lock(netMutex);
      locked = true;
      while (!unlock) std::this_thread::yield();
    });
    waitFor([&] { return locked.load(); });
    delayHook = [&](uint32_t ms) {
      if (ms == 20) cancelled = true;
    };
    JsonDocument out;
    const auto began = millis();
    assert(plannerRequest("GET", "obsolete", {}, out, &cancelled) == -1);
    assert(millis() - began < APP_LOCK_WAIT_MS && appCalls == 0 && checkins == 0);
    unlock = true;
    otherRequest.join();
  } else if (test == "request") {
    JsonDocument out;
    std::atomic<bool> cancelled{true};
    assert(plannerRequest("GET", "obsolete", {}, out, &cancelled) == -1 && appCalls == 0);
    cancelled = false;
    assert(plannerRequest("GET", "live", {}, out, &cancelled) == 200 && appCalls == 1);
    nextStatus = 500;
    assert(plannerRequest("POST", "action", "{}", out, &cancelled) == 500 && appCalls == 2);
    assert(!logged("synthetic-token"));
  } else if (test == "post-401") {
    JsonDocument out;
    refreshSucceeds = true;
    nextStatus = 401;
    assert(plannerRequest("POST", "action", "{}", out, nullptr) == 401);
    assert(appCalls == 1 && checkins == 0 && out["status"] == 401);
  } else if (test == "get-401") {
    JsonDocument out;
    refreshSucceeds = true;
    nextStatus = 401;
    assert(plannerRequest("GET", "today", {}, out, nullptr) == 200);
    assert(appCalls == 2 && checkins == 1 && out["status"] == 200);
  } else {
    assert(false);
  }
}
