#pragma once

#include <cstdint>

#include "KOReaderListActivity.h"
#include "reading/KOReaderSync.h"

// 登录 / 注册: checks (or creates) the account on the sync server with the
// saved username and key, bringing Wi-Fi up first. Back is ignored only while
// the request runs (a few seconds; the server answers or times out).
class KOReaderAuthActivity final : public KOReaderListActivity {
 public:
  KOReaderAuthActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool registerUser);

  void onEnter() override;
  void onExit() override;
  void loop() override;

 private:
  enum Kind : uint8_t { Status, PickWifi, Close };
  enum class Phase : uint8_t { NeedAccount, Wifi, NoWifi, Running, Done };

  void fillRows() override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override;
  void connect();
  void run();

  const bool register_;
  Phase phase_ = Phase::NeedAccount;
  uint32_t request_ = 0;
  kosync::Report report_;
  KOReaderWifiWait wifi_;
};
