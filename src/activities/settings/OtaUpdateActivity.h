#pragma once

#include <string>
#include <vector>

#include <bobo/net.h>
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "components/UpdateNotesView.h"
#include "network/BoBoCloud.h"
#include "network/OtaUpdater.h"

// 设置 → 系统 → 系统更新：当前版本、更新通道、检查更新、更新日志、历史版本（可回退）。
// 所有云端调用都是阻塞的，只在 loop()（主任务）里通过 pendingOp 执行，先切到 WORKING
// 状态并等一帧渲染完成，绝不在 render() 里联网。
class OtaUpdateActivity final : public UiListActivity {
 public:
  // Menu: the list page. Update: straight to the update detail (new-version
  // prompt's "Update now"); falls back to the list when nothing is available.
  enum class Entry : uint8_t { Menu, Update };

  explicit OtaUpdateActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Entry entry = Entry::Menu);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool preventAutoSleep() override { return state == WORKING || state == UPDATE_IN_PROGRESS; }
  // Full speed while a request or the install runs (no power saving then); the menu, a changelog or a release detail
  // left open waits like any page - before, the whole page was a busy loop.
  bool skipLoopDelay() override { return state == WORKING || state == UPDATE_IN_PROGRESS; }

 protected:
  int listCount() const override { return rowCount; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  const char* headerTitle() const override;

 private:
  enum State {
    WIFI_SELECTION,
    WORKING,
    MENU,
    RELEASES,
    DETAIL,
    MESSAGE,
    UPDATE_IN_PROGRESS,
    FAILED,
    FINISHED,
    SHUTTING_DOWN
  };
  enum class Op : uint8_t { None, Refresh, CheckUpdate, SetChannel, LoadChangelog, LoadReleases, FetchRelease, Install };
  enum class Row : uint8_t { Version, Channel, BindHint, Check, Changelog, History };
  // What the detail screen shows and what its primary button does.
  enum class DetailKind : uint8_t { Update, Changelog, Release };

  // Can't initialize this to 0 or the first render doesn't happen
  static constexpr unsigned int UNINITIALIZED_PERCENTAGE = 111;

  const Entry entry;
  State state = WIFI_SELECTION;
  unsigned int lastUpdaterPercentage = UNINITIALIZED_PERCENTAGE;
  OtaUpdater updater;
  // Optional detail line shown under the generic "Update failed" heading.
  // Points into the i18n string table (flash-resident, so no lifetime concern);
  // nullptr means no extra detail.
  const char* failedDetail = nullptr;
  OptionPopup popup;

  // --- pending blocking work (run from loop(), never from render()) --------
  Op pendingOp = Op::None;
  Op opAfterWifi = Op::None;
  std::string pendingChannel;
  std::string pendingReleaseId;
  bool pendingExplicit = false;

  // --- status / data -------------------------------------------------------
  bobocloud::Status cloud;
  std::vector<bobocloud::ReleaseInfo> releases;
  bool haveUpdate = false;
  bobocloud::UpdateInfo update;      // latest checkUpdate() result
  bobocloud::UpdateInfo installing;  // what Op::Install flashes

  // --- list rows (MENU / RELEASES); mutated under RenderLock --------------
  std::vector<Row> menuRows;
  std::vector<std::string> rowLabels, rowSubtitles, rowValues;
  std::vector<freeink::ui::ListItem> rowItems;
  int rowCount = 0;
  int menuSelection = 0;

  // --- detail / message screens ---------------------------------------------
  DetailKind detailKind = DetailKind::Update;
  State detailReturn = MENU;  // where Back leaves the detail screen
  std::string detailHeadline, detailMeta;
  const char* detailPrimary = nullptr;  // nullptr: no install button
  int detailReleaseIndex = -1;
  UpdateNotesView notes;
  std::string workingText;
  std::string messageText;
  State messageReturn = MENU;

  // Entry::Update: the first check opens the detail directly, and leaving
  // that detail closes the page (back to wherever the prompt was shown).
  bool entryHandled = false;
  bool checkFromEntry = false;
  bool detailExits = false;
  // Wi-Fi stays up while the page is open (checks, downloads); it lingers after.
  bobo::net::Lease wifi_;

  void setState(State next);
  void beginWork(const char* text);
  void runPendingOp();
  bool requireWifi(Op op);
  void onWifiResult(bool connected);

  void refreshCloudStatus();
  void rebuildMenuRows();
  void rebuildReleaseRows();
  void commitRows(size_t count);
  void showList(State listState, int selection);
  void showMessage(const std::string& text, State returnTo);
  // Fills the detail screen and switches to it.
  void openDetail(DetailKind kind, State returnTo, int releaseIndex, std::string headline, std::string meta,
                  const char* primary, const std::string& notesText);
  void showUpdateDetail(DetailKind kind, State returnTo);
  void showReleaseDetail(int index);
  void openChannelPicker();
  void confirmReleaseInstall();
  void primaryAction();
  void startInstall(const bobocloud::UpdateInfo& info, bool explicitRelease);
  void runInstall();

  void doRefresh();
  void doCheckUpdate();
  void doSetChannel();
  void doLoadChangelog();
  void doLoadReleases();
  void doFetchRelease();

  void detailLoop();
  void leaveDetail();
  void renderDetail();
  void renderProgress();

  struct DetailLayout {
    Rect meta, body, secondary, primary;
  };
  DetailLayout detailLayout() const;
};
