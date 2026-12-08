#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "activities/apps/AppImportSession.h"
#include "activities/apps/AppStoreSession.h"

// 应用商店 (docs/apps-platform.md, "App Store"): the BoBo cloud catalog for
// this board in three tabs — 推荐 (every app, then the 系统应用 built-ins),
// 分类 (grouped by category) and 更新 (installed apps with a newer version).
// A row shows the app's icon, name, summary, category and size, and an action
// pill (获取 / 打开 / 更新 / 下载中 n%): tapping the pill acts, tapping the
// rest of the row opens AppStoreDetailActivity. Vertical swipes page the
// current tab; horizontal swipes and the side page keys page it too and only
// past its first / last page move to the neighbouring tab (storepaging::step);
// tapping the tab strip and Left/Right switch tabs directly. Button
// boards move a cursor over the rows with Up/Down and open them with Confirm.
// The fourth tab, 我的 (我的应用), lists the bound account's own uploads from
// the catalog's "mine" list: name, version, a review badge (待审核 / 已通过 /
// 仅自己 / 未通过) and the same pill (安装 / 打开 / 更新 / 下载中 n%) through the
// store's install path; then the apps installed from it that the list no
// longer has. Not signed in, it offers 登录 instead.
// The fifth tab, 导入 (AppImportSession), lists the packages in the TF card's
// import folder with their checks (安装 / 更新 / 重装, or why this board cannot
// install one), the web upload page with its address and QR code while it is
// switched on, and the apps installed locally (打开, 应用信息 with uninstall).
class AppStoreActivity final : public Activity {
 public:
  AppStoreActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  ~AppStoreActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override {
    return session_.busy() || import_.busy() || import_.web() == AppImportSession::Web::On;
  }
  // The upload page is served from loop().
  bool skipLoopDelay() override { return import_.web() == AppImportSession::Web::On; }

 private:
  enum class Tab : uint8_t { Featured, Categories, Updates, Mine, Import };
  enum class Note : uint8_t {
    Status,
    Empty,
    UpToDate,
    ImportEmpty,
    Scanning,
    SignIn,       // 我的: not signed in
    MineEmpty,    // 我的: signed in, no uploads
    MineNoneHere, // 我的: uploads, none for this board / firmware
    MineSkipped,  // 我的: n more this device cannot install
  };
  struct Row {
    enum class Kind : uint8_t { Section, App, Builtin, Note, Web, Package, Local, Mine } kind = Kind::App;
    // App, Mine: catalog index (Mine: of a "mine" entry); Builtin: index into
    // builtins_; Section: category index, kSystemSection for 系统应用,
    // kImportSection / kLocalSection on the 导入 tab, kMineSection /
    // kMineLocalSection on the 我的 tab; Note: a Note; Package: index into
    // import_.packages(); Local: index into localApps_; Web: the upload page card.
    int16_t index = 0;
    int16_t count = 0;  // Section: rows under it
    int16_t y = 0;      // top, relative to the list band of its page
    int16_t height = 0;
  };
  static constexpr int16_t kSystemSection = -1;
  static constexpr int16_t kImportSection = -2;
  static constexpr int16_t kLocalSection = -3;
  static constexpr int16_t kMineSection = -4;
  static constexpr int16_t kMineLocalSection = -5;

  void layout();
  void addBuiltins();
  void showPage(int page);
  void selectTab(int tab);
  // Next / previous page of the current tab; past its ends, the neighbouring tab.
  void stepPage(int direction);
  int pageEnd() const;
  int listTop() const;
  int listBottom() const;
  // Row of rows_ under a tap on the current page, -1 for none.
  int rowAt(int x, int y) const;
  ::Rect pillRect(const Row& row, int top) const;
  std::string pillLabel(const Row& row) const;
  void handleTap(int x, int y);
  void activate(const Row& row, bool pill);
  void openDetail(const std::string& id, bool builtin, bool mine = false);
  void openSignIn();
  void addMineRows();
  void launch(const std::string& id);
  void moveSelection(int direction);
  void addImportRows();
  void activateImport(const Row& row, bool pill);
  int packageIndex(const std::string& file) const;
  void confirmInstall(int index);
  void confirmDelete(int index);
  void openInfo(const std::string& id);
  void drawWebRow(const Row& row, int top);

  void drawTabs();
  void drawRow(const Row& row, int top, bool focused, bool rule);
  // kind: the 轻应用 / 应用 tag right after the title (apps::appKindLabel); badge: a
  // second small outlined tag after it (a 我的应用 review status).
  void drawTextBlock(int x, int centerY, int width, const char* title, const char* line2, const char* line3,
                     const char* badge = nullptr, const char* kind = nullptr);

  AppStoreSession session_;
  Tab tab_ = Tab::Featured;
  std::vector<Row> rows_;
  std::vector<int> pageStart_{0};       // first row of each page
  std::vector<std::string> builtins_;   // ids of the built-ins listed under 系统应用
  AppImportSession import_;
  std::vector<std::string> localApps_;  // ids of the locally installed apps (导入 tab) or the
                                        // 我的应用 installs the list no longer has (我的 tab)
  int page_ = 0;
  int selected_ = -1;  // button cursor: a row of rows_, -1 = none
};
