#include "WebSetupService.h"
#include "apps/WeReadInstall.h"

#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadStore.h>
#include <bobo/net_wifi.h>
#include <bobo/os.h>

#include <atomic>

#include "CrossPointSettings.h"
#include <bobo/net.h>
#include "WebSetupActivity.h"
#include "WifiCredentialStore.h"
#include "activities/reader/WeReadStreamer.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadJobRunner.h"
#include "activities/weread/WeReadNativeRead.h"
#include "activities/weread/WeReadShelfActivity.h"
#include "activities/weread/WeReadSkillClient.h"
#include "network/BoBoCloud.h"
#include <bobo/time.h>
namespace WebSetupService {
namespace {
enum class Job { None, Connect, ConnectSaved, Scan, Terms, Verify, Finish, Cancel };
enum class Failure { None, Busy, SdCard, Wifi, Cancelled, Account, Network };
struct Network {
  char ssid[33] = {};
  int rssi = 0;
  bool secured = false;
};
std::atomic<bool> running{false}, cancelled{false}, accountConfigured{false};
std::atomic<bool> nativeVerified{false}, skillVerified{false}, accepted{false};
std::atomic<Failure> failure{Failure::None};
Job job = Job::None;
char ssid[33] = {}, password[65] = {};
Network networks[12];
unsigned networkCount = 0;
uint32_t deadline = 0;
bool finishing = false, initialized = false;
uint8_t finalMode = CrossPointSettings::WEREAD_NETWORK_OFFLINE;
std::unique_ptr<WeReadJobRunner> login;
const char* errorName(Failure value) {
  switch (value) {
    case Failure::None:
      return "";
    case Failure::Busy:
      return "busy";
    case Failure::SdCard:
      return "storage";
    case Failure::Wifi:
      return "wifi_failed";
    case Failure::Cancelled:
      return "cancelled";
    case Failure::Account:
      return "account_invalid";
    case Failure::Network:
      return "network_failed";
  }
  return "unknown";
}
void worker(void*) {
  Failure result = Failure::None;
  const uint32_t waiting = bobo::time::millis();
  while (weread::installed() && WeReadBackground::instance().busy() && !cancelled.load() && bobo::time::millis() - waiting < 10000)
    bobo::os::sleep_ms(20);
  if (cancelled.load())
    result = Failure::Cancelled;
  else if (weread::installed() && WeReadBackground::instance().busy())
    result = Failure::Busy;
  else if (!weread::installed() && (job == Job::Terms || job == Job::Verify))
    result = Failure::Cancelled;
  else if (job == Job::Terms) {
    if (WeReadStore::acceptDisclaimer())
      accepted = true;
    else
      result = Failure::SdCard;
  } else if (job == Job::Connect || job == Job::ConnectSaved) {
    if (job == Job::Connect && !WIFI_STORE.addCredential(ssid, password)) result = Failure::SdCard;
    if (result == Failure::None) {
      if (job == Job::Connect) {
        WIFI_STORE.setLastConnectedSsid(ssid);
        bobo::net::wifi::connect(ssid, password);  // stops the old station first
      } else {
        bobo::net::request();
      }
      const auto start = bobo::time::millis();
      while (!bobo::net::online() && !cancelled.load() && bobo::time::millis() - start < 15000)
        bobo::os::sleep_ms(50);
      if (!bobo::net::online()) result = Failure::Wifi;
    }
  } else if (job == Job::Scan) {
    // The scan drives the radio itself: the radio's task stands down meanwhile (net).
    bobo::net::wifi::beginSelection();
    bobo::net::wifi::mode(bobo::net::wifi::kSta);
    const int found = bobo::net::wifi::scan(false);
    networkCount = 0;
    for (int i = 0; i < found && networkCount < 12 && !cancelled.load(); ++i) {
      const String name = bobo::net::wifi::ssid(i);
      if (name.isEmpty()) continue;
      bool duplicate = false;
      for (unsigned j = 0; j < networkCount; ++j)
        if (name == networks[j].ssid) duplicate = true;
      if (duplicate) continue;
      auto& entry = networks[networkCount++];
      snprintf(entry.ssid, sizeof(entry.ssid), "%s", name.c_str());
      entry.rssi = bobo::net::wifi::rssi(i);
      entry.secured = bobo::net::wifi::encryptionType(i) != bobo::net::wifi::kAuthOpen;
    }
    bobo::net::wifi::scanDelete();
    bobo::net::wifi::endSelection();
    if (found < 0) result = Failure::Wifi;
  } else if (job == Job::Verify) {
    if (!bobo::net::online())
      result = Failure::Wifi;
    else {
      const auto native = WeReadNativeRead::renewStoredSession();
      if (native != WeReadNativeRead::Result::Ok) {
        LOG_ERR("SETUP", "WeRead session check failed: result=%u", static_cast<unsigned>(native));
        result = native == WeReadNativeRead::Result::Authentication ? Failure::Account : Failure::Network;
        if (result == Failure::Account) accountConfigured = false;
      } else {
        nativeVerified = true;
        accountConfigured = true;
        // The Skill API Key is kept in BoBo Cloud and works once this device is
        // signed in to the same BoBo account: a missing key does not fail setup.
        auto& skill = WeReadSkill::Client::getInstance();
        if (!cancelled.load() && skill.isAvailable() && skill.validateApiKey()) skillVerified = true;
      }
    }
  } else if (job == Job::Finish) {
    const uint8_t previous = SETTINGS.wereadNetworkMode;
    const bool wasComplete = SETTINGS.boboSetupComplete;
    SETTINGS.wereadNetworkMode = finalMode;
    SETTINGS.boboSetupComplete = true;
    if (!SETTINGS.saveToFile()) {
      SETTINGS.wereadNetworkMode = previous;
      SETTINGS.boboSetupComplete = wasComplete;
      result = Failure::SdCard;
    }
  } else if (job == Job::Cancel) {
  }
  if (cancelled.load()) result = Failure::Cancelled;
  memset(password, 0, sizeof(password));
  failure = result;
  running = false;
  bobo::os::task_exit();
}
bool start(Job next) {
  if (running.load() || (login && login->busy())) return false;
  login.reset();
  job = next;
  cancelled = false;
  failure = Failure::None;
  if (weread::installed()) {
    WeReadBackground::instance().cancelNetwork();
    WeReadStreamer::stop(true);
  }
  running = true;
  if (!bobo::os::spawn({"BoBoSetup", 8192, 1, bobo::os::Core::Background}, worker, nullptr)) {
    running = false;
    failure = Failure::Busy;
    memset(password, 0, sizeof(password));
    return false;
  }
  return true;
}
const char* phase() {
  if (running.load()) {
    switch (job) {
      case Job::Connect:
      case Job::ConnectSaved:
        return "wifi_connecting";
      case Job::Scan:
        return "scanning";
      case Job::Terms:
        return "saving_terms";
      case Job::Verify:
        return "verifying";
      case Job::Finish:
      case Job::Cancel:
        return "finishing";
      default:
        return "working";
    }
  }
  if (weread::installed() && login && login->busy())
    return login->state() == WeReadJobRunner::State::AwaitingScan ? "awaiting_scan" : "logging_in";
  if (weread::installed() && login && login->state() == WeReadJobRunner::State::Failed) return "login_failed";
  return failure.load() == Failure::None ? "ready" : "error";
}
void respond(Print& output, uint32_t id, const char* error) {
  JsonDocument doc;
  doc["id"] = id;
  doc["ok"] = !*error;
  doc["protocol"] = 1;
  doc["name"] = "BoBo";
  doc["version"] = CROSSPOINT_VERSION;
  doc["board"] = BoardConfig::ACTIVE.name;
  doc["hardwareId"] = bobocloud::hardwareId();
  doc["build"] = bobocloud::firmwareBuild();
  doc["cloudBound"] = bobocloud::status().bound;
  // The website saves the WeRead Skill API Key to the user's BoBo account; it is never sent over USB.
  const bool installed = weread::installed();
  doc["wereadInstalled"] = installed;
  if (installed) doc["skillKey"] = "cloud";
  doc["phase"] = phase();
  doc["error"] = *error ? error : errorName(failure.load());
  doc["setupActive"] = deadline != 0;
  doc["setupComplete"] = SETTINGS.boboSetupComplete;
  doc["wifiConnected"] = bobo::net::online();
  doc["savedNetworks"] = WIFI_STORE.getCredentialCount();
  doc["accountConfigured"] = installed && accountConfigured.load();
  doc["termsAccepted"] = installed && accepted.load();
  doc["nativeVerified"] = installed && nativeVerified.load();
  doc["skillVerified"] = installed && skillVerified.load();
  doc["networkMode"] = SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE ? "online" : "offline";
  if (installed && login && login->state() == WeReadJobRunner::State::Failed)
    doc["loginError"] = static_cast<unsigned>(login->error());
  if (!running.load() && job == Job::Scan) {
    auto list = doc["networks"].to<JsonArray>();
    for (unsigned i = 0; i < networkCount; ++i) {
      auto item = list.add<JsonObject>();
      item["ssid"] = networks[i].ssid;
      item["rssi"] = networks[i].rssi;
      item["secured"] = networks[i].secured;
    }
  }
  String frame;
  serializeJson(doc, frame);
  frame = "BOBO:" + frame;
  frame += '\n';
  output.write(reinterpret_cast<const uint8_t*>(frame.c_str()), frame.length());
}
}  // namespace
void handle(const char* json, Print& output, GfxRenderer& renderer, MappedInputManager& input) {
  const bool installed = weread::installed();
  if (!installed) {
    initialized = false;
    accepted = false;
    accountConfigured = false;
    nativeVerified = false;
    skillVerified = false;
  } else if (!initialized) {
    accepted = WeReadStore::hasAcceptedDisclaimer();
    auto session = makeUniqueNoThrow<WeReadStore::Session>();
    accountConfigured = session && WeReadStore::loadSession(*session);
    initialized = true;
  }
  JsonDocument request;
  if (deserializeJson(request, json) != DeserializationError::Ok) {
    respond(output, 0, "invalid_json");
    return;
  }
  const uint32_t id = request["id"] | 0U;
  const char* command = request["cmd"] | "";
  const char* error = "";
  const bool workerBusy = running.load() || (login && login->busy());
  if (!strcmp(command, "hello") || !strcmp(command, "status")) {
  } else if (!strcmp(command, "begin")) {
    if (workerBusy || finishing)
      error = "busy";
    else {
      auto activity = makeUniqueNoThrow<WebSetupActivity>(renderer, input);
      if (!activity)
        error = "cannot_start";
      else {
        login.reset();
        job = Job::None;
        failure = Failure::None;
        nativeVerified = false;
        skillVerified = false;
        deadline = bobo::time::millis() + 600000;
        if (installed) {
          WeReadBackground::instance().cancelNetwork();
          WeReadStreamer::stop(true);
        }
        activityManager.replaceActivity(std::move(activity));
      }
    }
  } else if (!strcmp(command, "cancel"))
    cancel();
  else if (!deadline || finishing)
    error = "setup_required";
  else if (!installed && (!strcmp(command, "accept_terms") || !strcmp(command, "verify") ||
                          !strcmp(command, "login") || !strcmp(command, "api_key")))
    error = "weread_not_installed";
  else if (!strcmp(command, "finish")) {
    const char* mode = request["networkMode"] | "offline";
    if (workerBusy)
      error = "busy";
    else if (installed && (!nativeVerified || !accepted))
      error = "verification_required";
    else if (strcmp(mode, "online") && strcmp(mode, "offline"))
      error = "invalid_mode";
    else {
      finalMode = !strcmp(mode, "online") ? CrossPointSettings::WEREAD_NETWORK_ONLINE
                                          : CrossPointSettings::WEREAD_NETWORK_OFFLINE;
      if (!start(Job::Finish)) error = "busy";
    }
  } else if (!strcmp(command, "accept_terms")) {
    if (!(request["accepted"] | false))
      error = "terms_required";
    else if (!start(Job::Terms))
      error = "busy";
  } else if (!strcmp(command, "verify")) {
    if (workerBusy)
      error = "busy";
    else if (!accepted)
      error = "terms_required";
    else {
      nativeVerified = false;
      skillVerified = false;
      if (!start(Job::Verify)) error = "busy";
    }
  } else if (!strcmp(command, "login")) {
    if (workerBusy)
      error = "busy";
    else if (!accepted)
      error = "terms_required";
    else if (!bobo::net::online())
      error = "wifi_required";
    else {
      nativeVerified = false;
      skillVerified = false;
      failure = Failure::None;
      if (!login) login = makeUniqueNoThrow<WeReadJobRunner>(renderer);
      if (!login || !login->start(WeReadJobRunner::Job::Login)) error = "cannot_start";
    }
  } else if (!strcmp(command, "scan") || !strcmp(command, "wifi.connect_saved")) {
    if (!start(!strcmp(command, "scan") ? Job::Scan : Job::ConnectSaved)) error = "busy";
  } else if (!strcmp(command, "wifi")) {
    const JsonString name = request["ssid"].as<JsonString>(), secret = request["password"].as<JsonString>();
    if (workerBusy)
      error = "busy";
    else if (!name.c_str() || !name.size() || name.size() > 32 || strlen(name.c_str()) != name.size() ||
             secret.size() > 64 || (secret.c_str() && strlen(secret.c_str()) != secret.size()))
      error = "invalid_wifi";
    else {
      snprintf(ssid, sizeof(ssid), "%s", name.c_str());
      snprintf(password, sizeof(password), "%s", secret.c_str() ? secret.c_str() : "");
      nativeVerified = false;
      skillVerified = false;
      if (!start(Job::Connect)) error = "busy";
    }
  } else if (!strcmp(command, "api_key")) {
    // Older setup pages sent the key here; it now goes to BoBo Cloud from the website.
    error = "key_in_cloud";
  } else
    error = "unknown_command";
  if (!*error && deadline && strcmp(command, "status") && strcmp(command, "hello")) deadline = bobo::time::millis() + 600000;
  respond(output, id, error);
}
void cancel() {
  cancelled = true;
  if (login) login->cancel();
  deadline = 0;
  finishing = true;
}
void loop() {
  // A setup session joins the saved network and keeps Wi-Fi up while the website drives
  // it (verify / login need it); it lingers after.
  static bobo::net::Lease wifi(false);
  if (!busy())
    wifi.release();
  else if (!wifi.held())
    wifi.connect();
  if (login && login->poll() && weread::installed() && login->state() == WeReadJobRunner::State::Succeeded) {
    accountConfigured = true;
    WeReadShelfActivity::markDirty();
  }
  if (deadline && static_cast<int32_t>(bobo::time::millis() - deadline) >= 0) cancel();
  if (finishing && !running.load() && (!login || !login->busy())) {
    if (start(Job::Cancel)) finishing = false;
  }
  if (job == Job::Finish && !running.load() && failure.load() == Failure::None) deadline = 0;
}
bool busy() { return running.load() || (login && login->busy()) || finishing || deadline != 0; }
bool copyQr(char* output, size_t size) {
  return weread::installed() && login && login->state() == WeReadJobRunner::State::AwaitingScan && login->copyQrUrl(output, size);
}
bool verifying() { return weread::installed() && running.load() && job == Job::Verify; }
}  // namespace WebSetupService
