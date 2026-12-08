#include "WifiSelectionActivity.h"
#include <bobo/time.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>
#include <Logging.h>
#include <TrustedTime.h>
#include <bobo/net_wifi.h>
#include <esp_mac.h>
#if !defined(SIMULATOR)
#include <esp_wifi.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "NetworkStartup.h"
#include <bobo/net.h>
#include "WifiCredentialStore.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "network/Cellular.h"
#include <bobo/sys.h>
namespace fui = freeink::ui;

namespace {

using JoinFailure = WifiSelectionActivity::JoinFailure;

// What the Wi-Fi driver reported about the picker's current join: written by
// the Arduino event task (onJoinEvent), read by the loop. Armed for one join
// at a time (attemptConnection() .. its verdict).
struct JoinTrack {
  std::mutex lock;
  bool armed = false;
  uint8_t ssid[32] = {};
  uint8_t ssidLen = 0;
  bool associated = false;    // STA_CONNECTED: the router accepted the join (password ok)
  bool gotIp = false;         // STA_GOT_IP after that
  bool disconnected = false;  // the last link event of this join was a disconnect
  uint16_t reason = 0;        // its 802.11 / driver reason code
  uint32_t lastDisconnectMs = 0;
};
JoinTrack joinTrack;

struct JoinSnapshot {
  bool associated = false;
  bool gotIp = false;
  bool disconnected = false;
  uint16_t reason = 0;
  uint32_t lastDisconnectMs = 0;
};

// 802.11 / ESP-IDF disconnect reasons (wifi_err_reason_t), as numbers so the
// classification does not depend on which IDF release named which constant.
constexpr uint16_t REASON_AUTH_EXPIRE = 2;
constexpr uint16_t REASON_DISASSOC_INACTIVITY = 4;
constexpr uint16_t REASON_ASSOC_TOOMANY = 5;
constexpr uint16_t REASON_ASSOC_LEAVE = 8;  // our own disconnect / stop
constexpr uint16_t REASON_MIC_FAILURE = 14;
constexpr uint16_t REASON_4WAY_HANDSHAKE_TIMEOUT = 15;
constexpr uint16_t REASON_802_1X_AUTH_FAILED = 23;
constexpr uint16_t REASON_BEACON_TIMEOUT = 200;
constexpr uint16_t REASON_NO_AP_FOUND = 201;
constexpr uint16_t REASON_AUTH_FAIL = 202;
constexpr uint16_t REASON_ASSOC_FAIL = 203;
constexpr uint16_t REASON_HANDSHAKE_TIMEOUT = 204;
constexpr uint16_t REASON_CONNECTION_FAIL = 205;
constexpr uint16_t REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY = 210;
constexpr uint16_t REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD = 211;
constexpr uint16_t REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD = 212;

// A WL_CONNECTED seen this soon after connect() may belong to the link it replaced.
constexpr unsigned long STALE_LINK_MS = 2500;

#if defined(SIMULATOR)
constexpr bool kJoinEvents = false;
#else
constexpr bool kJoinEvents = true;

// Caller holds joinTrack.lock.
bool isTrackedSsid(const uint8_t* ssid, const uint8_t length) {
  // An event without a name counts as this join's.
  if (length == 0) return true;
  return length == joinTrack.ssidLen && memcmp(ssid, joinTrack.ssid, length) == 0;
}

void onJoinEvent(bobo::net::wifi::Event id, bobo::net::wifi::EventInfo info) {
  std::lock_guard<std::mutex> guard(joinTrack.lock);
  if (!joinTrack.armed) return;
  switch (id) {
    case bobo::net::wifi::kEventStaConnected: {
      const auto& connected = info.wifi_sta_connected;
      if (!isTrackedSsid(connected.ssid, connected.ssid_len)) break;
      joinTrack.associated = true;
      joinTrack.disconnected = false;
      break;
    }
    case bobo::net::wifi::kEventStaDisconnected: {
      const auto& disconnected = info.wifi_sta_disconnected;
      // The previous link going down (another network, or our own stop) says
      // nothing about this join.
      if (!isTrackedSsid(disconnected.ssid, disconnected.ssid_len) || disconnected.reason == REASON_ASSOC_LEAVE) {
        break;
      }
      joinTrack.associated = false;
      joinTrack.gotIp = false;
      joinTrack.disconnected = true;
      joinTrack.reason = static_cast<uint16_t>(disconnected.reason);
      joinTrack.lastDisconnectMs = bobo::time::millis();
      break;
    }
    case bobo::net::wifi::kEventStaGotIp:
      if (joinTrack.associated) joinTrack.gotIp = true;
      break;
    default:
      break;
  }
}
#endif

void armJoinTrack(const std::string& ssid) {
  std::lock_guard<std::mutex> guard(joinTrack.lock);
  joinTrack.armed = true;
  joinTrack.ssidLen = static_cast<uint8_t>(std::min(ssid.size(), sizeof(joinTrack.ssid)));
  memcpy(joinTrack.ssid, ssid.data(), joinTrack.ssidLen);
  joinTrack.associated = false;
  joinTrack.gotIp = false;
  joinTrack.disconnected = false;
  joinTrack.reason = 0;
  joinTrack.lastDisconnectMs = 0;
}

void disarmJoinTrack() {
  std::lock_guard<std::mutex> guard(joinTrack.lock);
  joinTrack.armed = false;
}

JoinSnapshot readJoinTrack() {
  std::lock_guard<std::mutex> guard(joinTrack.lock);
  JoinSnapshot snapshot;
  snapshot.associated = joinTrack.associated;
  snapshot.gotIp = joinTrack.gotIp;
  snapshot.disconnected = joinTrack.disconnected;
  snapshot.reason = joinTrack.reason;
  snapshot.lastDisconnectMs = joinTrack.lastDisconnectMs;
  return snapshot;
}

JoinFailure classifyDisconnect(const uint16_t reason) {
  switch (reason) {
    case REASON_AUTH_FAIL:
    case REASON_4WAY_HANDSHAKE_TIMEOUT:
    case REASON_HANDSHAKE_TIMEOUT:
    case REASON_802_1X_AUTH_FAILED:
    case REASON_MIC_FAILURE:
      return JoinFailure::WrongPassword;
    case REASON_NO_AP_FOUND:
    case REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
      return JoinFailure::NotFound;
    case REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
      return JoinFailure::Security;
    case REASON_ASSOC_TOOMANY:
      return JoinFailure::ApFull;
    case REASON_AUTH_EXPIRE:
    case REASON_DISASSOC_INACTIVITY:
    case REASON_BEACON_TIMEOUT:
    case REASON_ASSOC_FAIL:
    case REASON_CONNECTION_FAIL:
      return JoinFailure::NoResponse;
    default:
      return JoinFailure::Other;
  }
}

// A verdict no retry of the same credentials would change: shown at once.
bool isFinalFailure(const JoinFailure kind) {
  return kind == JoinFailure::WrongPassword || kind == JoinFailure::NotFound || kind == JoinFailure::Security ||
         kind == JoinFailure::ApFull;
}

std::string failureText(const JoinFailure kind, const uint16_t reason) {
  switch (kind) {
    case JoinFailure::Start:
      return tr(STR_WIFI_ERR_START);
    case JoinFailure::WrongPassword:
      return tr(STR_WIFI_ERR_WRONG_PASSWORD);
    case JoinFailure::NotFound:
      return tr(STR_WIFI_ERR_NOT_FOUND);
    case JoinFailure::Security:
      return tr(STR_WIFI_ERR_SECURITY);
    case JoinFailure::ApFull:
      return tr(STR_WIFI_ERR_AP_FULL);
    case JoinFailure::NoResponse:
      return tr(STR_WIFI_ERR_NO_RESPONSE);
    case JoinFailure::NoIp:
      return tr(STR_WIFI_ERR_NO_IP);
    case JoinFailure::Timeout:
      return tr(STR_WIFI_ERR_TIMEOUT);
    case JoinFailure::None:
    case JoinFailure::Other:
    default: {
      char text[160];
      snprintf(text, sizeof(text), tr(STR_WIFI_ERR_CODE), static_cast<unsigned>(reason));
      return text;
    }
  }
}

}  // namespace

WifiSelectionActivity::WifiSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                             const bool autoConnect)
    : Activity("WifiSelection", renderer, mappedInput), UiAppHost(renderer), allowAutoConnect(autoConnect) {}

void WifiSelectionActivity::onRowEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  if (self->state != WifiSelectionState::NETWORK_LIST) return;
  if (event.value < 0 || event.value >= static_cast<int16_t>(self->networks.size())) return;
  self->selectedNetworkIndex = static_cast<size_t>(event.value);
  // Long-press a saved network to forget it (mirrors the Left-button hold in loop()).
  if (event.longPress) {
    if (self->networks[self->selectedNetworkIndex].hasSavedPassword) {
      self->app.clearTapFlash();
      self->promptForgetSelected();
    }
    return;
  }
  // Selection leaves this screen (password entry / connecting); a lingering
  // flash would gray an unrelated row.
  self->app.clearTapFlash();
  self->selectNetwork(static_cast<int>(self->selectedNetworkIndex));
}

void WifiSelectionActivity::onScanEvent(const fui::ActionEvent&, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  if (self->state != WifiSelectionState::NETWORK_LIST) return;
  self->app.clearTapFlash();  // the scan screen replaces this one
  self->startWifiScan();
}

void WifiSelectionActivity::onPromptEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  if (self->state == WifiSelectionState::SAVE_PROMPT) {
    self->savePromptSelection = event.value;
    self->app.clearTapFlash();  // the action leaves this screen
    self->confirmSavePrompt();
    return;
  }
  if (self->state == WifiSelectionState::FORGET_PROMPT) {
    self->forgetPromptSelection = event.value;
    self->app.clearTapFlash();  // the action leaves this screen
    self->confirmForgetPrompt();
  }
}

// The status screens' touch buttons. Each checks the state it was drawn for:
// a tap can land on a button of the previous frame.
void WifiSelectionActivity::onStatusEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<WifiSelectionActivity*>(user);
  switch (event.value) {
    case STATUS_SHOW_LIST:
      if (self->state == WifiSelectionState::AUTO_CONNECTING) {
        self->app.clearTapFlash();
        self->showNetworkListFromAutoConnect();
      } else if (self->state == WifiSelectionState::SCANNING && self->autoConnecting) {
        // The scan ends in the list instead of the next saved network.
        self->autoConnecting = false;
        self->manualNetworkListRequested = true;
        self->requestUpdate();
      }
      break;
    case STATUS_CANCEL_JOIN:
      if (self->state == WifiSelectionState::CONNECTING) {
        self->app.clearTapFlash();
        self->cancelJoin();
      }
      break;
    case STATUS_RETRY:
      if (self->state == WifiSelectionState::CONNECTION_FAILED) {
        self->app.clearTapFlash();
        self->retryAfterFailure();
      }
      break;
    case STATUS_BACK_TO_LIST:
      if (self->state == WifiSelectionState::CONNECTION_FAILED) {
        self->app.clearTapFlash();
        self->backToListAfterFailure();
      }
      break;
    default:
      break;
  }
}

void WifiSelectionActivity::confirmSavePrompt() {
  if (savePromptSelection == 0) {
    // User chose "Yes" - save the password
    RenderLock lock(*this);
    WIFI_STORE.addCredential(selectedSSID, enteredPassword);
  }
  // Complete - parent will start web server
  onComplete(true);
}

void WifiSelectionActivity::confirmForgetPrompt() {
  if (forgetPromptSelection == 1) {
    {
      RenderLock lock(*this);
      // User chose "Forget network" - forget the network
      WIFI_STORE.removeCredential(selectedSSID);
      // Update the network list to reflect the change
      const auto network = std::find_if(networks.begin(), networks.end(),
                                        [this](const WifiNetworkInfo& net) { return net.ssid == selectedSSID; });
      if (network != networks.end()) {
        network->hasSavedPassword = false;
      }
    }
    // A forgotten network does not stay joined (the rescan below then drops its tag).
    if (!connectedSsid.empty() && selectedSSID == connectedSsid) bobo::net::wifi::disconnectStation();
  }
  // Go back to network list (whether Cancel or Forget network was selected)
  startWifiScan();
}

void WifiSelectionActivity::promptForgetSelected() {
  selectedSSID = networks[selectedNetworkIndex].ssid;
  state = WifiSelectionState::FORGET_PROMPT;
  forgetPromptSelection = 0;  // Default to "Cancel"
  requestUpdate();
}

void WifiSelectionActivity::showNetworkList() {
  autoConnecting = false;
  state = WifiSelectionState::NETWORK_LIST;
  selectedNetworkIndex = 0;
  requestUpdate();
}

bool WifiSelectionActivity::movePromptSelection(int& selection) {
  if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
      mappedInput.wasPressed(MappedInputManager::Button::Left)) {
    if (selection > 0) {
      selection--;
      requestUpdate();
    }
    return true;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Down) ||
      mappedInput.wasPressed(MappedInputManager::Button::Right)) {
    if (selection < 1) {
      selection++;
      requestUpdate();
    }
    return true;
  }
  return false;
}

bool WifiSelectionActivity::connectWithSavedPassword() {
  const auto savedCred = WIFI_STORE.findCredential(selectedSSID);
  if (!savedCred || savedCred->password.empty()) return false;
  enteredPassword = savedCred->password;
  usedSavedPassword = true;
  LOG_DBG("WIFI", "Using saved credentials");
  attemptConnection();
  return true;
}

void WifiSelectionActivity::onEnter() {
  Activity::onEnter();
  // 4G carries the network: Wi-Fi stays off, and this page only says how to switch.
  cellularMode = cellular::selected();
  if (cellularMode) {
    requestUpdate();
    return;
  }
  bobo::net::wifi::beginSelection();
  // 超省电模式: the picker still joins, but the link would end with it; ask about 临时允许 first.
  NetworkStartup::noteSaverRefusal();

  // Load saved WiFi credentials - SD card operations need lock as we use SPI
  // for both
  {
    RenderLock lock(*this);
    WIFI_STORE.loadFromFile();
  }

  // Reset state
  selectedNetworkIndex = 0;
  networks.clear();
  networkRowItems.clear();
  hasSavedNetwork = false;
  realNetworkCount = 0;
  state = WifiSelectionState::SCANNING;
  selectedSSID.clear();
  connectedIP.clear();
  connectionError.clear();
  failureKind = JoinFailure::None;
  connectedSsid.clear();
  listNotice.clear();
  scanFailed = false;
  enteredPassword.clear();
  usedSavedPassword = false;
  savePromptSelection = 0;
  forgetPromptSelection = 0;
  autoConnecting = false;
  manualNetworkListRequested = false;
  joinedExisting = false;
  joinStartFailed = false;
  joinAssociated = false;
  autoAttemptedSsids.clear();
  const size_t savedCredentialCount = WIFI_STORE.getCredentialCount();
  autoAttemptedSsids.reserve(savedCredentialCount);

  // The join's progress and the reason a join fails come from the driver's events.
  disarmJoinTrack();
#if !defined(SIMULATOR)
  if (joinEventId == 0) joinEventId = bobo::net::wifi::events().onEvent(onJoinEvent);
#endif

  // Read the hardware-derived station MAC directly. WiFi.macAddress() depends
  // on the STA netif already existing, but this screen is entered while WiFi
  // is often still off (notably after an X4 Pro WiFi session).
  uint8_t mac[6] = {};
  char macStr[64];
  const esp_err_t macResult = esp_read_mac(mac, ESP_MAC_WIFI_STA);
  if (macResult == ESP_OK) {
    snprintf(macStr, sizeof(macStr), "%s %02x-%02x-%02x-%02x-%02x-%02x", tr(STR_MAC_ADDRESS), mac[0], mac[1], mac[2],
             mac[3], mac[4], mac[5]);
  } else {
    LOG_ERR("WIFI", "Failed to read station MAC (err=%d)", static_cast<int>(macResult));
    snprintf(macStr, sizeof(macStr), "%s --", tr(STR_MAC_ADDRESS));
  }
  cachedMacAddress = std::string(macStr);

  listNav.reset();
  resetUi();
  app.on(ACTION_ROW, &WifiSelectionActivity::onRowEvent, this);
  app.on(ACTION_SCAN, &WifiSelectionActivity::onScanEvent, this);
  app.on(ACTION_PROMPT, &WifiSelectionActivity::onPromptEvent, this);
  app.on(ACTION_STATUS, &WifiSelectionActivity::onStatusEvent, this);
  app.setScreen(&WifiSelectionActivity::listScreen, this);

  // Trigger first update to show scanning message
  requestUpdate();

  // Attempt to auto-connect to known networks. Try the last successful
  // network first for speed, then scan and try any visible saved networks by
  // signal strength. The user can interrupt this and show the scan result.
  if (allowAutoConnect && savedCredentialCount != 0) {
    const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
    if (!lastSsid.empty()) {
      const auto cred = WIFI_STORE.findCredential(lastSsid);
      if (cred && tryAutoConnectCredential(*cred)) {
        return;
      }
    }

    startWifiScan(true);
    return;
  }

  // Fallback to scanning
  startWifiScan();
}

void WifiSelectionActivity::onExit() {
  Activity::onExit();
  disarmJoinTrack();
#if !defined(SIMULATOR)
  if (joinEventId != 0) {
    bobo::net::wifi::removeEvent(joinEventId);
    joinEventId = 0;
  }
#endif
  if (cellularMode) return;

  LOG_DBG("WIFI", "Free heap at onExit start: %d bytes", bobo::sys::free_heap());

  // Stop any ongoing WiFi scan
  LOG_DBG("WIFI", "Deleting WiFi scan...");
  bobo::net::wifi::scanDelete();
  LOG_DBG("WIFI", "Free heap after scanDelete: %d bytes", bobo::sys::free_heap());
  bobo::net::wifi::endSelection();

  // Note: We do NOT disconnect WiFi here - the parent activity
  // (CrossPointWebServerActivity) manages WiFi connection state. We just clean
  // up the scan and task.

  LOG_DBG("WIFI", "Free heap at onExit end: %d bytes", bobo::sys::free_heap());
}

void WifiSelectionActivity::startWifiScan(const bool autoScan) {
  autoConnecting = autoScan;
  manualNetworkListRequested = false;
  // A working link stays up while the list is open: the list marks it, and
  // choosing it again returns at once. Anything else (a join in progress, a
  // failed one) is stopped before the scan.
  const bool keepLink = (bobo::net::wifi::mode() & bobo::net::wifi::kSta) != 0 && bobo::net::wifi::connected();
  {
    RenderLock lock(*this);
    listNav.reset();
    state = WifiSelectionState::SCANNING;
    scanFailed = false;
    if (!autoScan) listNotice.clear();
    networks.clear();
    // The cached rows point into the cleared networks' strings; drop them too.
    networkRowItems.clear();
    hasSavedNetwork = false;
    connectedSsid = keepLink ? bobo::net::wifi::ssid().c_str() : "";
  }
  requestUpdate();

  // Set WiFi mode to station
  if (!keepLink) bobo::net::wifi::disconnectStation();
  bobo::net::wifi::setMode(renderer, bobo::net::wifi::kSta);
  bobo::time::delay(100);

  // Start async scan
  scanStartTime = bobo::time::millis();
  bobo::net::wifi::scan(true);  // true = async scan
}

void WifiSelectionActivity::processWifiScanResults() {
  const int16_t scanResult = bobo::net::wifi::scanComplete();

  if (scanResult == bobo::net::wifi::kScanRunning && bobo::time::millis() - scanStartTime < SCAN_TIMEOUT_MS) {
    // Scan still in progress
    return;
  }

  if (scanResult < 0) {
    // Failed, or still running past SCAN_TIMEOUT_MS: the list says so and offers a rescan.
    LOG_ERR("WIFI", "Scan %s", scanResult == bobo::net::wifi::kScanRunning ? "timed out" : "failed");
#if !defined(SIMULATOR)
    if (scanResult == bobo::net::wifi::kScanRunning) bobo::net::wifi::scanStop();
#endif
    bobo::net::wifi::scanDelete();
    {
      RenderLock lock(*this);
      networks.clear();
      realNetworkCount = 0;
      scanFailed = true;
      appendHiddenNetworkEntry();
      rebuildNetworkRowItems();
    }
    showNetworkList();
    return;
  }

  // Scan complete, process results — deduplicate, keeping the strongest signal
  std::vector<WifiNetworkInfo> found;
  found.reserve(static_cast<size_t>(scanResult) + 1);

  for (int i = 0; i < scanResult; i++) {
    char ssid[33];
    strlcpy(ssid, bobo::net::wifi::ssid(i).c_str(), sizeof(ssid));
    const int32_t rssi = bobo::net::wifi::rssi(i);

    // Skip hidden networks (empty SSID)
    if (ssid[0] == '\0') {
      continue;
    }

    auto it = std::find_if(found.begin(), found.end(), [&ssid](const WifiNetworkInfo& n) { return n.ssid == ssid; });
    if (it == found.end()) {
      WifiNetworkInfo network;
      network.ssid = ssid;
      network.rssi = rssi;
      network.isEncrypted = (bobo::net::wifi::encryptionType(i) != bobo::net::wifi::kAuthOpen);
      network.hasSavedPassword = WIFI_STORE.hasSavedCredential(network.ssid);
      network.isConnected = !connectedSsid.empty() && network.ssid == connectedSsid;
      found.push_back(std::move(network));
    } else if (rssi > it->rssi) {
      it->rssi = rssi;
      it->isEncrypted = (bobo::net::wifi::encryptionType(i) != bobo::net::wifi::kAuthOpen);
    }
  }

  // The live link may miss its own scan: it is listed anyway.
  if (!connectedSsid.empty() &&
      std::none_of(found.begin(), found.end(), [](const WifiNetworkInfo& n) { return n.isConnected; })) {
    WifiNetworkInfo link;
    link.ssid = connectedSsid;
    link.rssi = bobo::net::wifi::rssi();
    link.isEncrypted = bobo::net::wifi::psk().length() > 0;
    link.hasSavedPassword = WIFI_STORE.hasSavedCredential(link.ssid);
    link.isConnected = true;
    found.push_back(std::move(link));
  }

  // Sort: the live link first, then saved networks, then the rest; each group
  // by signal strength (strongest first)
  std::sort(found.begin(), found.end(), [](const WifiNetworkInfo& a, const WifiNetworkInfo& b) {
    if (a.isConnected != b.isConnected) {
      return a.isConnected;
    }
    if (a.hasSavedPassword != b.hasSavedPassword) {
      return a.hasSavedPassword;
    }
    return a.rssi > b.rssi;
  });

  bobo::net::wifi::scanDelete();

  {
    RenderLock lock(*this);
    networks = std::move(found);
    realNetworkCount = networks.size();
    appendHiddenNetworkEntry();
    rebuildNetworkRowItems();
  }

  if (autoConnecting && !manualNetworkListRequested && tryNextSavedNetworkFromScan()) {
    return;
  }

  showNetworkList();
}

void WifiSelectionActivity::appendHiddenNetworkEntry() {
  // Synthetic list entry that lets the user type an SSID that is not broadcast.
  // ESP32 can join hidden APs as long as the SSID is supplied to WiFi.begin().
  WifiNetworkInfo placeholder;
  placeholder.rssi = 0;
  placeholder.isEncrypted = true;  // Treated as encrypted; an empty password still connects open APs
  placeholder.hasSavedPassword = false;
  placeholder.isHiddenPlaceholder = true;
  networks.push_back(std::move(placeholder));
}

void WifiSelectionActivity::clearConnectedMark() {
  RenderLock lock(*this);
  connectedSsid.clear();
  for (auto& network : networks) network.isConnected = false;
  rebuildNetworkRowItems();
}

void WifiSelectionActivity::selectNetwork(const int index) {
  if (index < 0 || index >= static_cast<int>(networks.size())) {
    return;
  }

  const auto& network = networks[index];

  // Synthetic "Add hidden network..." entry: prompt the user to type the SSID first
  if (network.isHiddenPlaceholder) {
    promptHiddenSsid();
    return;
  }

  selectedSSID = network.ssid;
  selectedRequiresPassword = network.isEncrypted;
  usedSavedPassword = false;
  enteredPassword.clear();
  autoConnecting = false;

  // Saved credentials for this network connect directly
  if (connectWithSavedPassword()) return;

  if (selectedRequiresPassword) {
    promptPasswordEntry();
  } else {
    // Connect directly for open networks
    attemptConnection();
  }
}

void WifiSelectionActivity::promptPasswordEntry() {
  // Show password entry
  state = WifiSelectionState::PASSWORD_ENTRY;
  // Don't allow screen updates while changing activity
  startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_ENTER_WIFI_PASSWORD),
                                                                 "",  // No initial text
                                                                 64,  // Max password length
                                                                 InputType::Text),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled) {
                             state = WifiSelectionState::NETWORK_LIST;
                           } else {
                             enteredPassword = std::get<KeyboardResult>(result.data).text;
                             // state will be updated in next loop iteration
                           }
                         });
}

void WifiSelectionActivity::promptHiddenSsid() {
  selectedSSID.clear();
  selectedRequiresPassword = true;  // Hidden networks are usually encrypted; empty password still joins open APs
  usedSavedPassword = false;
  enteredPassword.clear();
  autoConnecting = false;

  // Suppress rendering during the activity transition (see render()).
  state = WifiSelectionState::HIDDEN_SSID_ENTRY;
  startActivityForResult(std::make_unique<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_ENTER_WIFI_SSID),
                                                                 "",  // No initial text
                                                                 32,  // Max SSID length (IEEE 802.11: 32 bytes)
                                                                 InputType::Text),
                         [this](const ActivityResult& result) {
                           if (result.isCancelled) {
                             state = WifiSelectionState::NETWORK_LIST;
                             return;
                           }
                           selectedSSID = std::get<KeyboardResult>(result.data).text;
                           if (selectedSSID.empty()) {
                             state = WifiSelectionState::NETWORK_LIST;
                           }
                           // Otherwise stay in HIDDEN_SSID_ENTRY; loop() continues the flow.
                         });
}

bool WifiSelectionActivity::hasAttemptedAutoSsid(const std::string& ssid) const {
  return std::find(autoAttemptedSsids.begin(), autoAttemptedSsids.end(), ssid) != autoAttemptedSsids.end();
}

bool WifiSelectionActivity::tryAutoConnectCredential(const WifiCredential& cred) {
  if (hasAttemptedAutoSsid(cred.ssid)) {
    return false;
  }

  LOG_DBG("WIFI", "Attempting saved network");
  autoAttemptedSsids.push_back(cred.ssid);
  selectedSSID = cred.ssid;
  enteredPassword = cred.password;
  selectedRequiresPassword = !cred.password.empty();
  usedSavedPassword = true;
  autoConnecting = true;
  manualNetworkListRequested = false;
  attemptConnection();
  requestUpdate();
  return true;
}

bool WifiSelectionActivity::tryNextSavedNetworkFromScan() {
  for (const auto& network : networks) {
    if (!network.hasSavedPassword || hasAttemptedAutoSsid(network.ssid)) {
      continue;
    }

    const auto cred = WIFI_STORE.findCredential(network.ssid);
    if (cred && tryAutoConnectCredential(*cred)) {
      return true;
    }
  }
  return false;
}

void WifiSelectionActivity::handleAutoConnectFailure() {
  LOG_DBG("WIFI", "Saved network failed");
  bobo::net::wifi::disconnectStation();

  // Said above the list when no other saved network gets through.
  {
    char notice[320];
    snprintf(notice, sizeof(notice), tr(STR_WIFI_AUTO_FAILED_FMT), selectedSSID.c_str(), connectionError.c_str());
    RenderLock lock(*this);
    listNotice = notice;
  }

  if (!networks.empty()) {
    if (!tryNextSavedNetworkFromScan()) showNetworkList();
    return;
  }

  startWifiScan(true);
}

void WifiSelectionActivity::showNetworkListFromAutoConnect() {
  LOG_DBG("WIFI", "User requested manual network list");
  disarmJoinTrack();
  bobo::net::wifi::disconnectStation();
  autoConnecting = false;
  manualNetworkListRequested = true;

  if (networks.empty()) {
    startWifiScan(false);
    manualNetworkListRequested = true;
    return;
  }

  state = WifiSelectionState::NETWORK_LIST;
  selectedNetworkIndex = 0;
  requestUpdate();
}

void WifiSelectionActivity::attemptConnection() {
  {
    RenderLock lock(*this);
    state = autoConnecting ? WifiSelectionState::AUTO_CONNECTING : WifiSelectionState::CONNECTING;
    connectedIP.clear();
    connectionError.clear();
    failureKind = JoinFailure::None;
    if (!autoConnecting) listNotice.clear();
  }
  connectionStartTime = bobo::time::millis();
  lastProgressRender = connectionStartTime;
  joinedExisting = false;
  joinStartFailed = false;
  joinAssociated = false;
  armJoinTrack(selectedSSID);
  requestUpdate();

  bobo::net::prepare(renderer);
  const auto result =
      bobo::net::wifi::connect(selectedSSID.c_str(), selectedRequiresPassword ? enteredPassword.c_str() : "");
  if (result == bobo::net::ConnectResult::Failed || result == bobo::net::ConnectResult::Unavailable) {
    joinStartFailed = true;
  } else if (result == bobo::net::ConnectResult::Connected) {
    // Already on this network (the live link): no join events will follow.
    joinedExisting = true;
  }
  // Any new join stopped the station first: the link the list marked is gone.
  if (!connectedSsid.empty() && result != bobo::net::ConnectResult::Connected &&
      result != bobo::net::ConnectResult::Unavailable) {
    clearConnectedMark();
  }
}

unsigned long WifiSelectionActivity::joinTimeoutMs() const {
  const unsigned long base = autoConnecting ? bobo::net::wifi::kAutoJoinTimeoutMs : bobo::net::wifi::kJoinTimeoutMs;
  return joinAssociated ? base + DHCP_GRACE_MS : base;
}

void WifiSelectionActivity::checkConnectionStatus() {
  if (state != WifiSelectionState::CONNECTING && state != WifiSelectionState::AUTO_CONNECTING) {
    return;
  }

  const bobo::net::wifi::Status status = bobo::net::wifi::status();
  const JoinSnapshot join = readJoinTrack();
  // Without the event subscription the verdicts fall back to WiFi.status() alone.
  const bool events = kJoinEvents && joinEventId != 0;
  if (join.associated != joinAssociated) {
    // The router accepted the join (or dropped it): the stage line changes.
    joinAssociated = join.associated;
    lastProgressRender = bobo::time::millis();
    requestUpdate();
  }

  // Up on THIS join: an address arrived after the router accepted it, or the
  // station was already on this network. A WL_CONNECTED right after connect()
  // may still be the replaced link's; past STALE_LINK_MS it is this join's.
  const bool linkUp = status == bobo::net::wifi::kConnected && (joinedExisting || join.gotIp || !events ||
                                                 bobo::time::millis() - connectionStartTime >= STALE_LINK_MS);
  if (!joinStartFailed && linkUp) {
    disarmJoinTrack();
    // Successfully connected
    IPAddress ip = bobo::net::wifi::localIP();
    char ipStr[16];
    snprintf(ipStr, sizeof(ipStr), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
    connectedIP = ipStr;
    autoConnecting = false;

#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 2
    uint8_t connectedBssid[6] = {};
    bobo::net::wifi::bssid(connectedBssid);
    LOG_DBG("WIFI", "Connected BSSID: %02x:%02x:%02x:%02x:%02x:%02x, channel: %d, RSSI: %d dBm",
            static_cast<unsigned>(connectedBssid[0]), static_cast<unsigned>(connectedBssid[1]),
            static_cast<unsigned>(connectedBssid[2]), static_cast<unsigned>(connectedBssid[3]),
            static_cast<unsigned>(connectedBssid[4]), static_cast<unsigned>(connectedBssid[5]), bobo::net::wifi::channel(),
            bobo::net::wifi::rssi());
#endif

    // Sync RTC from NTP on the first successful WiFi connection only. The DS3231
    // drifts ~2 ppm so one sync is enough; users can force a re-sync from
    // Settings > System > Clock > Sync clock now.
    if (halClock.isAvailable() && !SETTINGS.clockHasBeenSynced) {
      if (halClock.syncFromNTP()) {
        SETTINGS.clockHasBeenSynced = 1;
        SETTINGS.saveToFile();
      }
    }

    // Every station join is a chance to snap the loan-clock floor to real
    // time (non-blocking; see TrustedTime).
    trustedtime::startSync();

    // Save this as the last connected network - SD card operations need lock as
    // we use SPI for both
    {
      RenderLock lock(*this);
      WIFI_STORE.setLastConnectedSsid(selectedSSID);
    }

    // If we entered a new password, ask if user wants to save it
    // Otherwise, immediately complete so parent can start web server
    if (!usedSavedPassword && !enteredPassword.empty()) {
      state = WifiSelectionState::SAVE_PROMPT;
      savePromptSelection = 0;  // Default to "Yes"
      requestUpdate();
    } else {
      // Using saved password or open network - complete immediately
      LOG_DBG("WIFI",
              "Connected with saved/open credentials, "
              "completing immediately");
      onComplete(true);
    }
    return;
  }

  if (joinStartFailed) {
    failJoin(JoinFailure::Start, 0);
    return;
  }

  if (events && join.disconnected) {
    // A wrong password, a missing network etc. fail at once; any other drop
    // waits a moment (Arduino retries the very first join once) and then fails.
    const JoinFailure kind = classifyDisconnect(join.reason);
    if (isFinalFailure(kind) || status == bobo::net::wifi::kConnectFailed || status == bobo::net::wifi::kNoSsid ||
        bobo::time::millis() - join.lastDisconnectMs >= DISCONNECT_GRACE_MS) {
      failJoin(kind, join.reason);
      return;
    }
  } else if (!events && (status == bobo::net::wifi::kConnectFailed || status == bobo::net::wifi::kNoSsid)) {
    failJoin(status == bobo::net::wifi::kNoSsid ? JoinFailure::NotFound : JoinFailure::Other, 0);
    return;
  }

  // Check for timeout
  if (bobo::time::millis() - connectionStartTime > joinTimeoutMs()) {
    if (join.associated) {
      failJoin(JoinFailure::NoIp, 0);
    } else if (join.reason != 0) {
      failJoin(classifyDisconnect(join.reason), join.reason);
    } else {
      failJoin(JoinFailure::Timeout, 0);
    }
    return;
  }

  // Keep the progress bar moving: no long stretch without visible change.
  if (bobo::time::millis() - lastProgressRender >= PROGRESS_REFRESH_MS) {
    lastProgressRender = bobo::time::millis();
    requestUpdate();
  }
}

void WifiSelectionActivity::failJoin(const JoinFailure kind, const uint16_t reason) {
  disarmJoinTrack();
  LOG_INF("WIFI", "Join failed: kind=%u reason=%u", static_cast<unsigned>(kind), static_cast<unsigned>(reason));
  {
    RenderLock lock(*this);
    failureKind = kind;
    connectionError = failureText(kind, reason);
  }
  if (autoConnecting) {
    handleAutoConnectFailure();
    return;
  }
  // No half-finished attempt (or the driver's own retry) lingers behind the message.
  bobo::net::wifi::disconnectStation();
  state = WifiSelectionState::CONNECTION_FAILED;
  requestUpdate();
}

bool WifiSelectionActivity::retryNeedsPassword() const {
  return failureKind == JoinFailure::WrongPassword && selectedRequiresPassword;
}

void WifiSelectionActivity::retryAfterFailure() {
  autoConnecting = false;
  if (retryNeedsPassword()) {
    // The router refused the password: type it again. A saved one is replaced
    // once the new one works (the save prompt follows the join).
    usedSavedPassword = false;
    enteredPassword.clear();
    promptPasswordEntry();
    return;
  }
  attemptConnection();
}

void WifiSelectionActivity::backToListAfterFailure() {
  autoConnecting = false;
  if (networks.empty()) {
    startWifiScan();
    return;
  }
  state = WifiSelectionState::NETWORK_LIST;
  requestUpdate();
}

void WifiSelectionActivity::cancelJoin() {
  LOG_DBG("WIFI", "Join cancelled");
  disarmJoinTrack();
  bobo::net::wifi::disconnectStation();
  autoConnecting = false;
  if (networks.empty()) {
    onComplete(false);
    return;
  }
  state = WifiSelectionState::NETWORK_LIST;
  requestUpdate();
}

void WifiSelectionActivity::loop() {
  if (cellularMode) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm))
      onComplete(false);
    return;
  }

  // The status screens' touch buttons (show the list, cancel, retry, back):
  // render() registered their hit rects; onStatusEvent dispatches.
  if (state == WifiSelectionState::SCANNING || state == WifiSelectionState::AUTO_CONNECTING ||
      state == WifiSelectionState::CONNECTING || state == WifiSelectionState::CONNECTION_FAILED) {
    const auto route = routeTouch(mappedInput);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;
  }

  // Check scan progress
  if (state == WifiSelectionState::SCANNING) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      bobo::net::wifi::scanDelete();
      onComplete(false);
      return;
    }
    if (autoConnecting && mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      autoConnecting = false;
      manualNetworkListRequested = true;
      requestUpdate();
    }
    processWifiScanResults();
    return;
  }

  // Check connection progress
  if (state == WifiSelectionState::CONNECTING || state == WifiSelectionState::AUTO_CONNECTING) {
    if (state == WifiSelectionState::AUTO_CONNECTING) {
      if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
        disarmJoinTrack();
        bobo::net::wifi::disconnectStation();
        onComplete(false);
        return;
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
        showNetworkListFromAutoConnect();
        return;
      }
    } else if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      // Stop a join that hangs instead of sitting out the timeout; the list stays.
      cancelJoin();
      return;
    }
    checkConnectionStatus();
    return;
  }

  // Reached once the hidden-network SSID has been entered (and was non-empty).
  if (state == WifiSelectionState::HIDDEN_SSID_ENTRY) {
    // A known hidden network connects with its saved password; otherwise prompt
    // (an empty password connects to open hidden APs).
    if (!connectWithSavedPassword()) promptPasswordEntry();
    return;
  }

  if (state == WifiSelectionState::PASSWORD_ENTRY) {
    // Reach here once password entry finished in subactivity
    attemptConnection();
    return;
  }

  // Handle save prompt state
  if (state == WifiSelectionState::SAVE_PROMPT) {
    // Touch goes through the FreeInkApp: render() registered the dialog
    // button hit rects; route the snapshot and let onPromptEvent dispatch.
    const auto route = routeTouch(mappedInput);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;  // dispatched to onPromptEvent

    if (movePromptSelection(savePromptSelection)) return;
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      confirmSavePrompt();
    } else if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      // Skip saving, complete anyway
      onComplete(true);
    }
    return;
  }

  // Handle forget prompt state
  if (state == WifiSelectionState::FORGET_PROMPT) {
    // Touch goes through the FreeInkApp: render() registered the dialog
    // button hit rects; route the snapshot and let onPromptEvent dispatch.
    const auto route = routeTouch(mappedInput);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;  // dispatched to onPromptEvent

    if (movePromptSelection(forgetPromptSelection)) return;
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      confirmForgetPrompt();
    } else if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      // Skip forgetting, go back to network list
      startWifiScan();
    }
    return;
  }

  // Handle connection failed state: Confirm retries (or re-enters the refused
  // password), Back returns to the list.
  if (state == WifiSelectionState::CONNECTION_FAILED) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      // The keyboard may open next: its first frame must not see this key's release.
      mappedInput.swallowRelease(MappedInputManager::Button::Confirm);
      retryAfterFailure();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      backToListAfterFailure();
    }
    return;
  }

  // Handle network list state
  if (state == WifiSelectionState::NETWORK_LIST) {
    if (manualNetworkListRequested) {
      if (!mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
        manualNetworkListRequested = false;
      }
      return;
    }

    // Check for Back button to exit (cancel)
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      onComplete(false);
      return;
    }

    // Check for Confirm button to select network or rescan
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (!networks.empty()) {
        selectNetwork(selectedNetworkIndex);
      } else {
        startWifiScan();
      }
      return;
    }

    if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      startWifiScan();
      return;
    }

    if (mappedInput.wasPressed(MappedInputManager::Button::Left) && selectedNetworkIndex < networks.size() &&
        networks[selectedNetworkIndex].hasSavedPassword) {
      promptForgetSelected();
      return;
    }

    // Touch goes through the FreeInkApp: render() registered the row hit
    // rects; route the snapshot and let onRowEvent dispatch. Long-press on a
    // network row fires "forget" while the finger is down.
    const auto route = routeTouch(mappedInput, /*withLongPress=*/true);
    if (route.routed && app.invalidated()) requestUpdate();
    if (route) return;  // dispatched to onRowEvent

    if (!networks.empty()) {
      // Swipes scroll the viewport; the selection stays put and button
      // navigation pulls the view back to it.
      const auto swipe = mappedInput.wasSwipe();
      if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
        const int delta = swipe == MappedInputManager::SwipeDir::Up ? listNav.visibleRows : -listNav.visibleRows;
        if (listNav.scrollBy(delta, static_cast<int>(networks.size()))) requestUpdate();
        return;
      }
    }

    const auto moveSelection = [this](const int index) {
      selectedNetworkIndex = static_cast<size_t>(index);
      listNav.selected = index;
      listNav.follow(static_cast<int>(networks.size()));
      requestUpdate();
    };
    buttonNavigator.onNext(
        [this, &moveSelection] { moveSelection(ButtonNavigator::nextIndex(selectedNetworkIndex, networks.size())); });
    buttonNavigator.onPrevious([this, &moveSelection] {
      moveSelection(ButtonNavigator::previousIndex(selectedNetworkIndex, networks.size()));
    });
  }
}

void WifiSelectionActivity::onComplete(const bool connected) {
  ActivityResult result;
  result.isCancelled = !connected;
  if (connected) {
    result.data = WifiResult{true, selectedSSID, connectedIP};
  }
  setResult(std::move(result));
  finish();
}
