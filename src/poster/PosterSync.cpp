#include "PosterSync.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <CryptoPsa.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include <bobo/net.h>
#include "activities/weread/WeReadSession.h"
#include "network/BoBoCloud.h"
#include "poster/PosterStore.h"
#include "util/PsramJson.h"
#include "util/Timezones.h"
#include <bobo/time.h>
namespace poster::sync {
namespace {

constexpr uint32_t kWorkerStack = 12 * 1024;  // TLS, like the weather and planner workers
constexpr uint32_t kWifiWaitMs = 15000;
constexpr int kTimeoutMs = 20000;
// Check-ins pull every half hour after the first of the boot; poster_sync tasks always do.
constexpr uint32_t kRepullMs = 30UL * 60 * 1000;
constexpr int kMaxAcksPerPull = 16;


std::atomic<bool> running{false};
std::atomic<bool> cancel{false};
std::atomic<bool> wanted{false};
std::atomic<bool> taskWanted{false};
std::atomic<bool> userWanted{false};  // 立即同步 that found no room yet
std::atomic<bool> pullUser{false};    // the pull starting is a 立即同步 (push off does not stop it)
std::atomic<uint32_t> gen{0};
std::atomic<uint8_t> lastState{static_cast<uint8_t>(State::Idle)};
std::atomic<int> added{0};
std::atomic<uint32_t> lastPullMs{0};

void setState(const State s) {
  lastState.store(static_cast<uint8_t>(s));
  ++gen;
}

bool sameHex(const char* expected, const uint8_t* digest) {
  static constexpr char kHex[] = "0123456789abcdef";
  if (strlen(expected) != crypto::SHA256_SIZE * 2) return false;
  for (size_t i = 0; i < crypto::SHA256_SIZE; ++i) {
    if (tolower(static_cast<unsigned char>(expected[i * 2])) != kHex[digest[i] >> 4] ||
        tolower(static_cast<unsigned char>(expected[i * 2 + 1])) != kHex[digest[i] & 15])
      return false;
  }
  return true;
}

// One file into <folder>/<name>.part, checked (size, SHA-256), then moved into place.
bool fetch(const Download& d) {
  if (d.size > kMaxFileBytes) {
    LOG_ERR("POSTER", "%s/%s: %u bytes is too large", d.id, d.name, static_cast<unsigned>(d.size));
    return false;
  }
  const std::string path = folder(d.id) + "/" + d.name;
  const std::string part = path + ".part";
  bobo::storage::remove(part.c_str());
  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("POSTER", part, out)) return false;
  crypto::Sha256 sha;
  uint32_t written = 0;
  bool ok = true;
  const int status = bobocloud::posterDownload(
      std::string(d.url.c_str(), d.url.size()),
      [&](const uint8_t* data, const size_t len) {
        if (cancel.load()) {
          ok = false;
          return false;
        }
        if (written + len > kMaxFileBytes || (d.size && written + len > d.size) || out.write(data, len) != len) {
          ok = false;
          return false;
        }
        sha.update(data, len);
        written += static_cast<uint32_t>(len);
        return true;
      },
      kTimeoutMs, &cancel);
  out.close();
  uint8_t digest[crypto::SHA256_SIZE];
  const bool complete = status == 200 && ok && written > 0 && (!d.size || written == d.size) && sha.finish(digest);
  if (!complete || (d.sha256[0] && !sameHex(d.sha256, digest))) {
    LOG_ERR("POSTER", "%s/%s: download failed (HTTP %d, %u/%u bytes%s)", d.id, d.name, status,
            static_cast<unsigned>(written), static_cast<unsigned>(d.size), complete ? ", sha256 mismatch" : "");
    bobo::storage::remove(part.c_str());
    return false;
  }
  if (!bobo::storage::replaceFile(part.c_str(), path.c_str())) {
    bobo::storage::remove(part.c_str());
    return false;
  }
  fileReady(d.id, d.file, written);
  LOG_INF("POSTER", "%s/%s: %u bytes", d.id, d.name, static_cast<unsigned>(written));
  return true;
}

// downloaded / applied / dismissed back to the cloud. A failure keeps the rest for the next pull.
void flushAcks() {
  PendingAck acks[kMaxAcksPerPull];
  const int n = pendingAcks(acks, kMaxAcksPerPull);
  for (int i = 0; i < n && !cancel.load(); ++i) {
    JsonDocument req;
    req["state"] = ackName(acks[i].state);
    std::string body;
    serializeJson(req, body);
    JsonDocument resp(psramJson());
    const int code = bobocloud::posterRequest("POST", std::string("/") + acks[i].id, body, resp, kTimeoutMs, &cancel);
    if ((code >= 200 && code < 300) || code == 404 || code == 410)
      ackSent(acks[i].id, acks[i].state);
    else
      break;
  }
}

void run() {
  added.store(0);
  // Released before the task ends; it keeps Wi-Fi up for this pull (in the check-in's
  // window, or brought up for 立即同步).
  bobo::net::Lease wifi;
  if (!wifi.wait(kWifiWaitMs, &cancel)) {
    setState(State::Offline);
    return;
  }
  State result = State::Failed;
  JsonDocument doc(psramJson());
  const int code = bobocloud::posterRequest("GET", "", "", doc, kTimeoutMs, &cancel);
  if (code == 401 || code == 403) {
    result = State::NotBound;
  } else if (code == 200 && doc["posters"].is<JsonArrayConst>()) {
    // The account's planner time zone (its daily posters' dates): the clock's zone
    // while none was chosen on the device (util/Timezones, applied on the main loop).
    timezones::noteCloudZone(doc["tz"] | "");
    DownloadList downloads;
    downloads.reserve(8);
    added.store(mergeRemote(doc["posters"].as<JsonArrayConst>(), downloads));
    doc.clear();
    int fetched = 0, failed = 0;
    for (const auto& d : downloads) {
      if (cancel.load()) break;
      if (fetch(d))
        ++fetched;
      else if (!cancel.load())
        ++failed;
    }
    flushAcks();
    cleanup(false);
    LOG_INF("POSTER", "pull: %d new, %d/%u files, %d failed", added.load(), fetched,
            static_cast<unsigned>(downloads.size()), failed);
    result = failed && !fetched ? State::Failed : State::Ok;
  } else if (!bobo::net::online()) {
    result = State::Offline;
  }
  noteSync(result == State::Ok);
  setState(result);
}

void worker(void*) {
  // The push setting is read here, not on the main loop: the library loads on first use
  // (an SD scan of every poster, a few hundred ms).
  if (pullUser.load() || settings().push != Push::Off)
    run();
  else
    setState(State::Idle);
  lastPullMs.store(bobo::time::millis() | 1);
  bobo::net::endJob();
  running.store(false);
  bobo::os::task_exit();
}

bool startWorker() {
  if (running.exchange(true)) return false;
  cancel.store(false);
  setState(State::Running);
  if (!bobo::os::spawn({"poster", kWorkerStack, 1, bobo::os::Core::Background}, worker, nullptr)) {
    LOG_ERR("POSTER", "worker allocation failed (stack/TCB)");
    running.store(false);
    setState(State::Failed);
    return false;
  }
  return true;
}

}  // namespace

bool start(const bool userInitiated) {
  if (userInitiated) bobo::net::noteUserRequest();
  if (running.load()) return false;
  if (!bobo::net::tryJob(kWorkerStack)) {
    // Not lost: tick() starts it once the network-job slot is free and there is room.
    (userInitiated ? userWanted : taskWanted).store(true);
    LOG_INF("POSTER", "pull queued (another network job, a voice chat or low RAM)");
    return true;
  }
  pullUser.store(userInitiated);
  if (startWorker()) return true;
  bobo::net::endJob();
  return false;
}

void onCheckin(const bool task) {
  if (task)
    taskWanted.store(true);
  else
    wanted.store(true);
}

void tick() {
  if (running.load()) return;
  const bool user = userWanted.load();
  const bool task = user || taskWanted.load();
  if (!task && !wanted.load()) return;
  // The 微信读书 app has the network to itself; the pull waits until it closes.
  if (WeReadSession::active()) return;
  const uint32_t last = lastPullMs.load();
  if (!task && last && bobo::time::millis() - last < kRepullMs) {
    wanted.store(false);
    return;
  }
  // One background network job at a time; behind another the radio's window stays open.
  if (!bobo::net::tryJob(kWorkerStack)) {
    bobo::net::keepWindow();
    return;
  }
  wanted.store(false);
  taskWanted.store(false);
  userWanted.store(false);
  pullUser.store(user);
  if (!startWorker()) bobo::net::endJob();
}

bool busy() { return running.load(); }

State state() { return static_cast<State>(lastState.load()); }

uint32_t generation() { return gen.load(); }

int lastAdded() { return added.load(); }

}  // namespace poster::sync
