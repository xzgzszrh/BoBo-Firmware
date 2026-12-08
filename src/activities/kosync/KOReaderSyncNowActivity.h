#pragma once

#include <cstdint>
#include <string>

#include "KOReaderListActivity.h"
#include "reading/KOReaderSync.h"

// 同步进度 for one local book: this device's position against its kosync
// record, then 上传本机进度 / 用云端进度 / 取消.
//
// Taking the cloud position finishes with a ProgressChangeResult (spine,
// visible offset, percentage) for an open reader to move to; a closed book
// has it written to its progress.bin already. Anything else finishes
// cancelled. Back is ignored only while a request runs.
class KOReaderSyncNowActivity final : public KOReaderListActivity {
 public:
  KOReaderSyncNowActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string bookPath);

  void onEnter() override;
  void onExit() override;
  void loop() override;

 private:
  enum Kind : uint8_t { Status, Local, Cloud, Upload, UseCloud, PickWifi, OpenSettings, Close };
  enum class Phase : uint8_t { NoAccount, Wifi, NoWifi, Fetching, Compared, Uploading, Finished, Failed };

  void fillRows() override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override;
  void begin();
  void connect();
  void fetch();
  void upload();
  void useCloud();
  void leave();

  std::string path_;
  Phase phase_ = Phase::NoAccount;
  uint32_t request_ = 0;
  kosync::Report compared_;
  kosync::Report report_;
  KOReaderWifiWait wifi_;
  const char* message_ = nullptr;  // Finished / Failed text
  bool applied_ = false;
  uint32_t finishAt_ = 0;
};
