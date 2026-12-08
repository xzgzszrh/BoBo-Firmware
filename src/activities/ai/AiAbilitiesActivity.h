#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/AppIconUi.h"
#include "util/ButtonNavigator.h"

// What the AI can use. Installed apps whose tools run in BoBo Cloud (an
// mcp.json) are connected once their cloud connection is ready; the state is
// the connection list the app pages last fetched (apps::cloud::cached()), so
// nothing here goes to the network. Call from the UI task: it reads the app
// registry.
namespace aiabilities {

struct App {
  std::string id;
  std::string name;
  std::string line;    // what the AI can do with it, or what is missing
  bool ready = false;  // the cloud connection is ready
  bool known = true;   // false: no connection list fetched since boot
  bool hasIcon = false;
};

// The installed apps with cloud tools, ready ones first.
std::vector<App> apps();
// What 我的 › 能力 and 设置 › AI 能力 say: "2 个应用" (the ready ones),
// "待接通" while none is ready, "未添加应用" without such apps.
std::string summary(const std::vector<App>& apps);
// What the AI can do with this device itself (src/ai/VoiceTools.cpp).
const char* deviceLine();

}  // namespace aiabilities

// AI 能力: 已接通, the apps the AI can
// use plus 这台设备; 待接通, the apps whose connection is not ready, each with
// a pill that opens the app's own page (it shows what to set up and refreshes
// the connection list); 去应用商店添加. Pages when the rows do not fit.
class AiAbilitiesActivity final : public Activity {
 public:
  AiAbilitiesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AiAbilities", renderer, mappedInput) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool buffersInputDuringRender() const override { return true; }

 private:
  struct Row {
    aiabilities::App app;  // id empty: this device
    appicon::Bitmap icon;
  };
  // One band of a page, top to bottom.
  struct Block {
    enum class Kind : uint8_t { Intro, ReadyLabel, ReadyRow, PendingLabel, PendingRow, Store };
    Kind kind = Kind::Intro;
    int index = 0;  // ReadyRow / PendingRow: into ready_ / pending_
    int y = 0;
  };

  void load();
  void layout();
  int blockHeight(Block::Kind kind) const;
  int contentTop() const;
  int contentBottom() const;
  // Button targets: the pending rows' pills, then the store pill.
  int targetCount() const { return static_cast<int>(pending_.size()) + 1; }
  int pageOfTarget(int target) const;
  int targetAt(int x, int y) const;
  void activate(int target);
  void open(const std::string& appId);
  void showPage(int page);
  void drawRow(const Row& row, int y, bool pending, bool focused) const;

  std::vector<Row> ready_;  // the apps, then this device
  std::vector<Row> pending_;
  std::vector<std::vector<Block>> pages_;
  int page_ = 0;
  int selected_ = -1;  // button cursor target, -1 none
  ButtonNavigator navigator_;
};
