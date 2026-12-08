#pragma once

#include <I18n.h>
#include <WeReadStore.h>

#include <atomic>
#include <string>

#include "activities/Activity.h"
#include "activities/weread/WeReadJobRunner.h"
#include "activities/weread/WeReadShelfIndex.h"
#include "util/ButtonNavigator.h"

class WeReadAccountActivity final : public Activity {
 public:
  WeReadAccountActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool forceLogin = false);
  ~WeReadAccountActivity() override = default;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  bool buffersInputDuringRender() const override { return true; }

 private:
  enum class State : uint8_t {
    Info,            // Signed in account details
    ConnectingWifi,  // Powering up and associating Wi-Fi
    Connecting,      // Requesting WeChat QR code / server handshake
    WaitingScan,     // Showing QR code for WeChat scan
    Syncing,         // Logged in, syncing shelf
    Success,         // Action succeeded
    Error            // Error message & options
  };

  void loadState();
  void startLogin(bool networkApproved = false);
  void doSignOut();
  void openWifiConfig();
  void activateOption(int index);
  void openSkillKey();
  void goBack();
  int menuTop_ = 0, rowHeight_ = 74, firstRow_ = 0, visibleRows_ = 1;
  std::string nickname_;

  WeReadJobRunner runner_;
  // Render-side copy of the login QR URL; the runner's own buffer is written by its worker.
  char qrUrl_[256] = {};
  bool forceLogin_ = false;
  WeReadShelfIndex shelf_;
  WeReadStore::Session session_;
  bool signedIn_ = false;
  State state_ = State::Info;
  std::string errorMessage_;
  ButtonNavigator buttonNavigator_;
  int selectedOption_ = 0;
  int selectedErrorOption_ = 0;

  // Wi-Fi connection tracking
  bool waitingForWifi_ = false;
  unsigned long wifiConnectStartTime_ = 0;
  std::string connectingSsid_;
};
