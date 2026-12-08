#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/themes/BaseTheme.h"
#include "util/PsramJson.h"
#include "weather/Weather.h"

class OptionPopup;

// 天气, a built-in app (weather::, bobo-cloud docs/API.md "设备端天气"). One
// page per city of the user's list (default first): a large icon and the
// temperature, the condition, feels-like / humidity / wind, today's high-low,
// rain, UV, sunrise and sunset, the next 12 hours and 7 days. Swipes or the
// side keys change the city (page dots), the header icon refreshes. 管理城市
// lists the synced cities (default, up / down, remove) and 添加城市 offers
// built-in cities (the keyboard has no Chinese), 从我的地址添加 (the user's saved
// places, GET /api/device/v1/places, added under their label) and a QR code to
// the website for any other. The last response is cached on SD and shown offline with its
// time. FAST refresh throughout; HALF once when the QR code appears.
class WeatherActivity final : public Activity {
 public:
  WeatherActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~WeatherActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  // Input landing during a render replays afterwards; loop() then runs under
  // the render lock, so it shares doc_ and targets_ with render() safely.
  bool buffersInputDuringRender() const override { return true; }

 private:
  enum class Screen : uint8_t { City, Manage, Add, Places };
  enum class Action : uint8_t { None, Manage, SignIn, Retry, OpenAdd, City, Preset, OpenPlaces, Place, PlacesRetry };
  enum class MenuItem : uint8_t { Refresh, Manage, MakeDefault, MoveUp, MoveDown, Remove };
  struct Target {
    Rect rect;
    Action action = Action::None;
    int index = -1;
  };

  // Data and requests.
  void onWeatherChanged();
  void reload();
  void followCity();
  int cityCount() const;
  JsonObjectConst cityAt(int index) const;
  bool hasCityNamed(const char* name) const;
  bool notBound() const;
  void startRefresh(bool userInitiated);
  bool beginChange(const char* addedName);
  void setBanner(std::string text);

  // Input.
  void act(const Target& target);
  void goBack();
  void stepCity(int dir);
  void stepSelection(int dir);
  void openCityMenu();
  void openManageMenu(int index);
  void runMenu(int index);
  void confirmRemove(int index);
  void addPreset(int index);
  // 我的地址: the saved places (fetched when the screen opens), one tap adds one as a city.
  void openPlaces();
  void reloadPlaces();
  int placeCount() const;
  JsonObjectConst placeAt(int index) const;
  void addPlace(int index);

  // Drawing.
  void addTarget(const Rect& rect, Action action, int index = -1);
  int contentTop() const;
  int contentBottom() const;
  void drawCityScreen();
  void drawStatusLine(JsonObjectConst city, int y);
  void drawCity(JsonObjectConst city, int y, int bottom);
  int drawCurrent(JsonObjectConst city, int y);
  int drawStats(JsonObjectConst city, int y);
  int drawHours(JsonObjectConst city, int y);
  void drawDays(JsonObjectConst city, int y, int bottom);
  void drawMessage(const char* title, const char* body, const char* primary, Action primaryAction,
                   const char* secondary, Action secondaryAction);
  void drawManage();
  void drawAdd();
  void drawPlaces();
  void drawBanner();
  void drawCentered(int fontId, int cx, int y, const char* text, bool black = true);
  int pillRow(int y, const char* const* labels, const bool* solid, const Action* actions, int count);
  void updatedText(char* out, size_t size) const;

  std::unique_ptr<OptionPopup> popup_;
  JsonDocument doc_{psramJson()};
  bool hasData_ = false;
  uint32_t seenGen_ = 0;
  weather::Status status_ = weather::Status::Idle;
  Screen screen_ = Screen::City;
  int city_ = 0;
  std::string cityId_;   // the city on screen, kept across reloads
  int menuCity_ = -1;      // the row the open menu was opened on
  std::string menuCityId_;  // and its city: the list may change while the menu is open
  MenuItem menu_[6] = {};
  int menuCount_ = 0;
  int pendingRemove_ = -1;  // a menu picked 删除: confirm on the next loop pass
  int addPage_ = 0;
  int addPages_ = 1;
  JsonDocument placesDoc_{psramJson()};  // copy of weather::places()
  bool hasPlaces_ = false;
  weather::Status placesStatus_ = weather::Status::Idle;
  bool placesWanted_ = false;  // fetch the places once no request runs
  int placesPage_ = 0;
  int placesPages_ = 1;
  int selected_ = 0;  // button boards: the target under the cursor (Manage, Add, messages)
  std::vector<Target> targets_;
  std::string banner_;
  uint32_t bannerUntil_ = 0;
  uint32_t lastRefreshMs_ = 0;
  bool changePending_ = false;  // a city change runs: its result shows in the banner
  std::string addedName_;
  bool qrShown_ = false;  // the QR code got its HALF refresh
  bool bound_ = false;    // the device's BoBo account (cached: status() copies strings under a lock)
  bool refused_ = false;  // the last request was a change the cloud refused (its message showed); data is fine
  int bannerBottom_ = 0;  // where the banner sits, set by each screen's draw
};
