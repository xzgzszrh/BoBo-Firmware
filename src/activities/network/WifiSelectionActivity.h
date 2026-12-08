#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include "util/ButtonNavigator.h"

struct WifiCredential;

// Structure to hold WiFi network information
struct WifiNetworkInfo {
  std::string ssid;
  int32_t rssi;
  bool isEncrypted;
  bool hasSavedPassword;             // Whether we have saved credentials for this network
  bool isHiddenPlaceholder = false;  // Synthetic "Add hidden network..." list entry
  bool isConnected = false;          // The station's live link (kept while the list is open)
};

// WiFi selection states
enum class WifiSelectionState {
  AUTO_CONNECTING,    // Trying to connect to the last known network
  SCANNING,           // Scanning for networks
  NETWORK_LIST,       // Displaying available networks
  HIDDEN_SSID_ENTRY,  // Entering SSID for a hidden network
  PASSWORD_ENTRY,     // Entering password for selected network
  CONNECTING,         // Attempting to connect
  SAVE_PROMPT,        // Asking user if they want to save the password
  CONNECTION_FAILED,  // Connection failed
  FORGET_PROMPT       // Asking user if they want to forget the network
};

/**
 * WifiSelectionActivity is responsible for scanning WiFi APs and connecting to them.
 * It will:
 * - Try the saved networks on entry (unless autoConnect is false), else scan
 * - List the networks: the live link first, then saved ones, then the rest,
 *   each group by signal strength; every row shows a signal/lock glyph and a
 *   已连接 / 已保存 tag. A live link stays up while the list is open.
 * - Allow selection and launch KeyboardEntryActivity for password if needed
 * - Show each step on screen (scanning, joining the router, getting an IP
 *   address, with a progress bar) and say why a join failed (wrong password,
 *   network not found, unsupported security, router full, no answer, no IP
 *   address, timeout), with retry / re-enter password / back to the list
 * - Save the password if requested
 * - Call onComplete callback when connected or cancelled
 *
 * The onComplete callback receives true if connected successfully, false if cancelled.
 */
class WifiSelectionActivity final : public Activity, private UiAppHost {
 public:
  // Why the last join failed (CONNECTION_FAILED, the list notice).
  enum class JoinFailure : uint8_t {
    None,
    Start,          // the radio refused to start the join
    WrongPassword,  // authentication / 4-way handshake failed
    NotFound,       // no access point with this name answered
    Security,       // the access point's security is not supported
    ApFull,         // the access point has too many stations
    NoResponse,     // association or authentication timed out
    NoIp,           // associated, but DHCP gave no address in time
    Timeout,        // nothing happened in time
    Other,          // another 802.11 reason code
  };

 private:
  ButtonNavigator buttonNavigator;

  WifiSelectionState state = WifiSelectionState::SCANNING;
  size_t selectedNetworkIndex = 0;
  std::vector<WifiNetworkInfo> networks;
  // Number of real (scanned) networks, excluding the synthetic hidden-network entry
  size_t realNetworkCount = 0;

  // Row buffers derived from `networks`, rebuilt only when it changes
  // (processWifiScanResults(), a forgotten or dropped link) instead of on
  // every repaint. Rebuilt under the RenderLock: the render task reads them.
  std::vector<freeink::ui::ListItem> networkRowItems;
  bool hasSavedNetwork = false;  // a saved network is listed (the touch forget hint)
  void rebuildNetworkRowItems();

  // Selected network for connection
  std::string selectedSSID;
  bool selectedRequiresPassword = false;

  // Connection result
  std::string connectedIP;
  // Why the last join failed, as shown on screen.
  std::string connectionError;
  JoinFailure failureKind = JoinFailure::None;

  // The network the station was joined to when the scan started; the scan
  // keeps that link up and the list marks it.
  std::string connectedSsid;
  // One-off message above the list (a saved network that could not be joined).
  std::string listNotice;
  // The last scan failed or timed out (shown instead of "no networks").
  bool scanFailed = false;
  unsigned long scanStartTime = 0;

  // Password to potentially save (from keyboard or saved credentials)
  std::string enteredPassword;

  // Cached MAC address string for display
  std::string cachedMacAddress;

  // Whether network was connected using a saved password (skip save prompt)
  bool usedSavedPassword = false;

  // Whether to attempt auto-connect on entry
  const bool allowAutoConnect;

  // 4G carries the network (network/Cellular): a hint to switch to Wi-Fi instead of the list.
  bool cellularMode = false;

  // Whether we are attempting to auto-connect or auto-scan saved networks.
  bool autoConnecting = false;

  // True from the Confirm press that stops auto-connect until that button is released.
  bool manualNetworkListRequested = false;

  // Saved SSIDs already attempted during the current auto-connect session.
  std::vector<std::string> autoAttemptedSsids;

  // Save/forget prompt selection (0 = Yes, 1 = No)
  int savePromptSelection = 0;
  int forgetPromptSelection = 0;

  // Connection timeouts. A join that reached the router (password accepted)
  // gets DHCP_GRACE_MS more for its address.
  // The join timeouts themselves are per platform: bobo::net::wifi::kJoinTimeoutMs / kAutoJoinTimeoutMs
  // (ESP32 15000 / 7000; SiFli, whose join takes longer, 20000 / 14000).
  static constexpr unsigned long DHCP_GRACE_MS = 8000;
  // A disconnect whose reason is not final (Arduino retries the very first
  // join once) fails the join when nothing follows it for this long.
  static constexpr unsigned long DISCONNECT_GRACE_MS = 4000;
  static constexpr unsigned long SCAN_TIMEOUT_MS = 15000;
  // The connecting screen's progress bar repaints this often.
  static constexpr unsigned long PROGRESS_REFRESH_MS = 3000;
  unsigned long connectionStartTime = 0;
  unsigned long lastProgressRender = 0;
  // connect() found the station already on this network.
  bool joinedExisting = false;
  // connect() could not start the join.
  bool joinStartFailed = false;
  // The router accepted the join (password ok); waiting for an address.
  bool joinAssociated = false;
  // Event subscription for the join's progress and disconnect reasons (0 = none).
  size_t joinEventId = 0;

  // The UiAppHost app hosts every state's content: the network list, the
  // save/forget prompts and the status screens (scanning, connecting, failed)
  // with their touch buttons (themed rows and dialogs, touch routing).
  // Viewport memory (top/visibleRows) for the network list; `selected` is
  // mirrored from selectedNetworkIndex at build/move time.
  freeink::ui::ListNav listNav;

  static constexpr freeink::ui::ActionId ACTION_ROW = 1;
  static constexpr freeink::ui::ActionId ACTION_SCAN = 2;
  static constexpr freeink::ui::ActionId ACTION_PROMPT = 3;
  static constexpr freeink::ui::ActionId ACTION_STATUS = 4;
  // ACTION_STATUS values: the status screens' touch buttons.
  static constexpr int16_t STATUS_SHOW_LIST = 0;      // stop auto-connect, show the list
  static constexpr int16_t STATUS_CANCEL_JOIN = 1;    // stop a manual join, back to the list
  static constexpr int16_t STATUS_RETRY = 2;          // failed: retry / re-enter the password
  static constexpr int16_t STATUS_BACK_TO_LIST = 3;   // failed: back to the list

  static void listScreen(UiScreen& screen, void* user);
  static void onRowEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onScanEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onPromptEvent(const freeink::ui::ActionEvent& event, void* user);
  static void onStatusEvent(const freeink::ui::ActionEvent& event, void* user);
  void buildListScreen(UiScreen& screen);
  void buildNetworkList(UiScreen& screen);
  void buildPromptDialog(UiScreen& screen);
  void buildStatusScreen(UiScreen& screen);
  void drawButtonHintsForState();

  void startWifiScan(bool autoScan = false);
  void processWifiScanResults();
  void appendHiddenNetworkEntry();
  void selectNetwork(int index);
  void promptHiddenSsid();
  void promptPasswordEntry();
  void attemptConnection();
  void checkConnectionStatus();
  // Ends the join with this reason: the failed screen, or the next saved network.
  void failJoin(JoinFailure kind, uint16_t reason);
  // The join's time limit; longer once the router accepted it.
  unsigned long joinTimeoutMs() const;
  // The live link is gone (another network was chosen): drop its 已连接 tag.
  void clearConnectedMark();
  // The failed screen's actions.
  bool retryNeedsPassword() const;
  void retryAfterFailure();
  void backToListAfterFailure();
  // Stops a manual join and returns to the list.
  void cancelJoin();
  bool tryAutoConnectCredential(const WifiCredential& cred);
  bool tryNextSavedNetworkFromScan();
  void handleAutoConnectFailure();
  // Leaves auto-connect and shows the scanned list from the top.
  void showNetworkList();
  // Opens the forget prompt for networks[selectedNetworkIndex].
  void promptForgetSelected();
  // Up/Left and Down/Right move a two-option prompt; true when one was pressed.
  bool movePromptSelection(int& selection);
  // Applies the save / forget prompt choice.
  void confirmSavePrompt();
  void confirmForgetPrompt();
  // Connects to selectedSSID with its saved password; false when none is saved.
  bool connectWithSavedPassword();
  void showNetworkListFromAutoConnect();
  bool hasAttemptedAutoSsid(const std::string& ssid) const;

  void onComplete(bool connected);

 public:
  explicit WifiSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool autoConnect = true);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override {
    return !cellularMode && (state == WifiSelectionState::SCANNING || state == WifiSelectionState::AUTO_CONNECTING ||
                             state == WifiSelectionState::CONNECTING);
  }
  bool ownsConfirmHold() const override { return true; }
};
