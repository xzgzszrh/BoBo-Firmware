#pragma once

#include "apps/AppInUse.h"

#include <ArduinoJson.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <bobo/net.h>
#include "activities/UiListActivity.h"
#include "apps/CloudApps.h"
#include "apps/CloudUi.h"
#include "mcp/McpTool.h"

struct CloudAppJob;

// The graphical UI of an app whose tools run in BoBo Cloud
// (docs/apps-platform.md, "ui.json"): the screens declared in the app's
// ui.json or, without one, a panel of the tools its cloud connection offers.
// Screens stack inside this activity; their data comes from tool calls made
// on a worker task (one at a time) and cached in PSRAM. When the connection
// is missing or not ready, the screen shows a QR code to the BoBo website.
class CloudAppActivity final : public UiListActivity {
 public:
  CloudAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appId);
  ~CloudAppActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool preventAutoSleep() override { return job_ != nullptr; }

 private:
  enum class Phase : uint8_t { Connecting, Setup, Failed, Ready };
  enum class Kind : uint8_t { Menu, List, Detail, Form, Text, Json, Picker, Qr };
  enum RowType : uint8_t { RowItem, RowHeader, RowText, RowEmpty };
  static constexpr int16_t kInfoRow = -2;  // Row::ref of the 应用信息 entry
  enum ButtonKind : uint8_t {
    BtnAction,  // ref: index into the screen's "actions"
    BtnSubmit,
    BtnPrevPage,
    BtnNextPage,
    BtnRetry,
    BtnGate,  // ref: index into the screen's "requires"
    BtnInfo,
    BtnSignIn,
    BtnFormPrev,
    BtnFormNext,
  };

  struct Row {
    mcp::PsramString title;
    mcp::PsramString subtitle;
    mcp::PsramString value;
    int16_t ref = -1;  // source index: item, menu entry, JSON member, option
    RowType type = RowItem;
    bool tappable = false;
    bool opensText = false;  // a long value: tapping shows `subtitle` in full
    bool toggle = false;
    bool checked = false;
  };
  using Rows = std::vector<Row, mcp::PsramAllocator<Row>>;

  struct Button {
    std::string label;
    ButtonKind kind = BtnAction;
    int16_t ref = -1;
    bool enabled = true;
  };

  struct Card {
    std::string label;
    std::string value;
    int16_t ref = -1;
    bool tappable = false;
  };

  // One screen on the stack.
  struct Frame {
    Frame();
    uint32_t serial = 0;
    std::string screenId;
    Kind kind = Kind::Menu;
    JsonVariantConst def;  // the screen in uiDoc_ (null for internal screens)
    std::string title;
    JsonDocument params;
    JsonDocument input;
    JsonDocument options;    // Picker: [{label, value}]
    JsonDocument tabParams;  // [{...}] per tab
    apps::cloud::ResultPtr data;
    JsonVariantConst root;  // Json: the node shown (inside data)
    std::string loadKey;    // the call `data` came from
    bool loading = false;
    bool loadFailed = false;
    std::string error;
    int page = 1;
    int tab = -1;
    int tabWindow = 0;
    int formPage = 0;
    int pickerField = -1;  // Picker: field index in the frame below
    std::string qrUrl;     // Qr
    std::string text;      // Text screens opened from a long value
    freeink::ui::ListNav nav;
    bool dirty = true;
    // Derived from the above by rebuild(); read by the render task.
    Rows rows;
    std::vector<Button> buttons;
    std::vector<Card> cards;
    std::vector<std::string> tabs;
    std::string note;  // centered message when there are no rows
    std::string description;
    std::vector<int16_t> formFields;  // visible field indexes
  };

  struct CacheEntry {
    std::string key;
    apps::cloud::ResultPtr result;
    uint32_t at = 0;
    uint32_t ttlMs = 0;
  };

  struct LoadSpec {
    std::string tool;
    std::string args;
    std::string select;
    std::string key;
    uint32_t ttlMs = 0;
  };

  // A tapped action waiting for its confirmation or call.
  struct PendingAction {
    uint32_t frameSerial = 0;
    JsonVariantConst action;
    JsonDocument item;
    int index = -1;
    bool active = false;
    PendingAction();
  };

  // --- UiListActivity -------------------------------------------------------
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  const char* headerTitle() const override;
  void drawChrome() override;
  bool handleCustomInput() override;
  void onBackButton() override;
  freeink::ui::ListNav& activeNav() override;
  void navigateButtons() override;

  // --- setup ----------------------------------------------------------------
  bool loadManifest();
  bool loadUi();
  void buildToolPanel(const apps::cloud::Connection& conn);
  void applySnapshot(const apps::cloud::SnapshotPtr& snapshot, apps::cloud::ListOutcome outcome);
  void showSetup(const std::string& message, const std::string& url);
  void showFailed(const std::string& message, bool signIn);
  void openInfo();
  void openSignIn();
  void retryConnect();

  // --- jobs -----------------------------------------------------------------
  void pump();
  bool startJob(const std::shared_ptr<CloudAppJob>& job);
  void finishJob();
  void startLoad(Frame& frame, const LoadSpec& spec);
  bool loadSpecFor(const Frame& frame, JsonVariantConst load, const apps::cloudui::Scope& scope, LoadSpec& out) const;
  bool frameNeedsLoad(Frame& frame, LoadSpec& spec);
  JsonVariantConst frameLoadDef(const Frame& frame) const;
  apps::cloud::ResultPtr cacheGet(const std::string& key);
  void cachePut(const LoadSpec& spec, const apps::cloud::ResultPtr& result);
  void cacheDrop(const std::string& key);
  void filterArgs(const std::string& tool, JsonDocument& args) const;
  void handleCallError(apps::cloud::CallError error, const std::string& message);

  // --- frames ---------------------------------------------------------------
  Frame* top() const { return frames_.empty() ? nullptr : frames_.back().get(); }
  Frame* frameBySerial(uint32_t serial) const;
  static Kind parseKind(const char* kind);
  static bool hasAction(JsonVariantConst v);
  std::unique_ptr<Frame> newFrame(Kind kind);
  // make*() build a frame from the scope (which may point into frames that
  // are about to be popped); push it afterwards.
  std::unique_ptr<Frame> makeScreen(const std::string& id, JsonVariantConst params, const apps::cloudui::Scope& scope);
  std::unique_ptr<Frame> makeViewer(const std::string& title, JsonVariantConst node,
                                    const apps::cloud::ResultPtr& owner);
  std::unique_ptr<Frame> makeQr(const std::string& title, const std::string& url);
  bool openScreen(const std::string& id, JsonVariantConst params, const apps::cloudui::Scope& scope);
  void pushFrame(std::unique_ptr<Frame> frame);
  void popFrames(int count);
  void openText(const std::string& title, const std::string& text);
  void openJsonChild(Frame& frame, int ref);
  void choosePickerOption(Frame& frame, int ref);
  void refreshTop();
  void markAllDirty();
  apps::cloudui::Scope scopeFor(const Frame& frame) const;

  // --- rows -----------------------------------------------------------------
  void rebuild(Frame& frame);
  void buildMenuRows(const Frame& frame, Rows& rows, std::vector<Card>& cards) const;
  void buildListRows(const Frame& frame, Rows& rows) const;
  void buildDetailRows(const Frame& frame, Rows& rows) const;
  void buildJsonRows(JsonVariantConst node, Rows& rows) const;
  void buildPickerRows(const Frame& frame, JsonVariantConst options, Rows& rows) const;
  void buildOptions(const Frame& frame, JsonDocument& options) const;
  static void buildTextRows(const std::string& text, Rows& rows);
  void buildButtons(const Frame& frame, size_t rowCount, std::vector<Button>& buttons) const;
  bool buildTabs(const Frame& frame, std::vector<std::string>& tabs, JsonDocument& tabParams) const;
  bool gateOpen(const Frame& frame, int& failed) const;
  JsonVariantConst listItems(const Frame& frame, const apps::cloudui::Scope& scope) const;
  JsonVariantConst listItemAt(const Frame& frame, int ref, std::string& key) const;
  void addItemRow(JsonVariantConst rowDef, bool hasRowDef, const apps::cloudui::Scope& scope, int16_t ref,
                  bool tappable, Rows& rows) const;

  // --- actions --------------------------------------------------------------
  void runAction(Frame& frame, JsonVariantConst action, JsonVariantConst item, int index);
  void continueAction();
  void finishAction(const apps::cloud::ResultPtr& callResult);
  void tapButton(int index);
  void tapCard(int index);
  void tapTab(int index);
  void tapField(int index);
  void stepField(int index, int direction);
  void submitForm(Frame& frame);
  void selectTab(Frame& frame, int tab);
  void changePage(Frame& frame, int delta);
  void setBanner(const std::string& text);
  void saveStateValue(const char* key, const std::string& value);

  // --- render ---------------------------------------------------------------
  void buildSetupScreen(UiScreen& screen);
  void buildFrameScreen(UiScreen& screen, Frame& frame);
  void buildForm(UiScreen& screen, Frame& frame);
  void buildQr(UiScreen& screen, const std::string& message, const std::string& hint, const std::string& url);
  void buildButtonBand(UiScreen& screen, const std::vector<Button>& buttons);
  void buildBanner(UiScreen& screen, const std::string& text);
  void buildCards(UiScreen& screen, const Frame& frame);
  void buildTabBar(UiScreen& screen, const Frame& frame);
  std::string fieldValueText(const Frame& frame, JsonVariantConst field) const;
  std::vector<Button> phaseButtons() const;
  static void rowProvider(void* ctx, uint16_t index, freeink::ui::ListItem& item);
  static void actionTrampoline(const freeink::ui::ActionEvent& event, void* user);

  static constexpr freeink::ui::ActionId ACTION_BUTTON = ACTION_USER;
  static constexpr freeink::ui::ActionId ACTION_CARD = ACTION_USER + 1;
  static constexpr freeink::ui::ActionId ACTION_TAB = ACTION_USER + 2;
  static constexpr freeink::ui::ActionId ACTION_FIELD = ACTION_USER + 3;
  static constexpr freeink::ui::ActionId ACTION_STEP = ACTION_USER + 4;

  std::string appId_;
  apps::AppInUse inUse_{appId_};
  std::string appName_;
  std::string prefix_;
  bool hasUi_ = false;
  // ui.json without mcp.json: it can only call BoBo's built-in tools (bobo.*),
  // which need no connection on the website, so a locally imported app works
  // before it is published.
  bool builtinOnly_ = false;
  bool uiFromTools_ = false;
  // Wi-Fi stays up while the app is open; it lingers after.
  bobo::net::Lease wifi_{false};

  JsonDocument uiDoc_;
  JsonDocument stateDoc_;
  JsonDocument appDoc_;  // {"id", "name"} for {{app.x}}

  Phase phase_ = Phase::Connecting;
  std::string phaseMessage_;
  std::string phaseUrl_;
  bool phaseSignIn_ = false;
  apps::cloud::SnapshotPtr snapshot_;
  const apps::cloud::Connection* conn_ = nullptr;  // inside snapshot_

  std::vector<std::unique_ptr<Frame>> frames_;
  uint32_t nextSerial_ = 1;
  std::vector<CacheEntry> cache_;
  std::shared_ptr<CloudAppJob> job_;
  PendingAction pending_;
  std::string banner_;
  freeink::ui::ListNav idleNav_;
  std::atomic<int> formPages_{1};
  std::atomic<bool> qrPainted_{false};  // the QR on screen got its clean (HALF) refresh
};
