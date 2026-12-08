#pragma once

#include <memory>
#include <string>

#include <bobo/net.h>
#include "activities/Activity.h"
#include "network/BoBoCloud.h"

struct BoBoAccountJob;

// 设置 → BoBo 账号：查看绑定状态、扫码登录（设备码）、退出登录。
// Cloud calls run on their own task so Back still works when Wi-Fi drops or the
// server is slow; a job abandoned by Back finishes in the background.
class BoBoAccountActivity final : public Activity {
 public:
  explicit BoBoAccountActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("BoBoAccount", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return state == LOADING || state == SHOW_CODE; }

 private:
  enum State { WIFI_SELECTION, LOADING, SIGNED_IN, SIGNED_OUT, SHOW_CODE, SUCCESS, FAILED };

  State state = WIFI_SELECTION;
  std::string errorMessage;
  std::string ownerName;
  bobocloud::DeviceCode code;
  unsigned long pollIntervalMs = 5000;
  unsigned long nextPollMs = 0;
  unsigned long deadlineMs = 0;
  std::shared_ptr<BoBoAccountJob> job;
  // Wi-Fi stays up while the page is open (it polls the sign-in); it lingers after.
  bobo::net::Lease wifi_;

  void connectWifi();
  void onWifiSelectionComplete(bool success);
  void refresh();
  void startSignIn();
  void signOut();
  void poll();
  bool startJob(uint8_t kind);
  void finishJob();
  void setState(State next, const char* error = nullptr);
};
