#pragma once
#include <ArduinoJson.h>
#include <PersistableStore.h>
#include <SdPaths.h>

#include <cstdint>
#include <string>

class CrossPointState : public PersistableStore<CrossPointState> {
  CrossPointState() = default;

  friend class PersistableStore<CrossPointState>;

 public:
  static constexpr uint8_t SLEEP_RECENT_COUNT = 16;

  std::string openEpubPath;
  uint16_t recentSleepImages[SLEEP_RECENT_COUNT] = {};
  uint8_t recentSleepPos = 0;
  uint8_t recentSleepFill = 0;
  uint16_t recentOverlaySleepImages[SLEEP_RECENT_COUNT] = {};
  uint8_t recentOverlaySleepPos = 0;
  uint8_t recentOverlaySleepFill = 0;
  uint8_t lastBoBoWallpaper = UINT8_MAX;
  uint8_t readerActivityLoadCount = 0;
  bool lastSleepFromReader = false;
  // When the reader last closed, epoch seconds from the trusted clock (0 =
  // never or unknown). The Today page's focus slot reads it (planner/TodayFocus.h).
  uint32_t lastReadAt = 0;
  bool showBootScreen = true;
  // The BoBo account's time zone as the cloud last reported it (IANA name, "" =
  // unknown); the clock uses it while no zone was ever chosen (util/Timezones).
  std::string cloudTimezone;

  static const char* getFilePath() { return sdpaths::kStateFile; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  bool isRecentSleep(uint16_t idx, uint8_t checkCount) const;
  bool isRecentOverlaySleep(uint16_t idx, uint8_t checkCount) const;

  void pushRecentSleep(uint16_t idx);
  void pushRecentOverlaySleep(uint16_t idx);
};

#define APP_STATE CrossPointState::getInstance()
