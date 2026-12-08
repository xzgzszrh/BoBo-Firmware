#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "activities/Activity.h"
#include "activities/apps/AppStoreSession.h"

// An app's page in the 应用商店: a large icon with the name, developer,
// category and version, the primary button (获取 / 打开 / 更新 / 下载中 n%) and
// 卸载 for installed store apps, a strip with version, size and date, then
// 简介, 功能, 需要 (requirements, and a QR code of the app's BoBo website
// connection page when it needs setup there), 更新说明 and 信息. The text is
// laid out once and paged: vertical or horizontal swipes and the side keys
// turn pages. Built-ins open the same page with their tr() texts. Opened from
// 我的应用 (mine), it shows the account's own upload: its review status in the
// hero and the strip, and installs that version.
class AppStoreDetailActivity final : public Activity {
 public:
  // id: a catalog app (builtin = false) or a built-in's registry id; mine: the
  // catalog's "mine" entry of that id rather than the published one.
  AppStoreDetailActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, AppStoreSession& session,
                         std::string id, bool builtin, bool mine = false);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return session_.busy(); }

 private:
  struct Block {
    enum class Kind : uint8_t { Hero, Section, Text, Bullet, Info, Qr, Gap } kind = Kind::Text;
    const char* text = nullptr;  // Text/Bullet: the line in its source text; Section: the label
    uint16_t len = 0;            // Text/Bullet: bytes of the line
    int16_t index = 0;           // Info: entry of info_
    bool first = false;          // Bullet: first line of an item (draws the dot)
    int16_t y = 0;               // top, relative to the page's content band
    int16_t height = 0;
  };
  enum class Focus : uint8_t { Primary, Uninstall };

  // Catalog index (store apps; -1 when it left the catalog) and the installed app, if any.
  int catalogIndex() const;
  void layout();
  void addSection(const char* label);
  void addText(const char* text, Block::Kind kind);
  void addLine(const char* line, size_t len, Block::Kind kind, bool first);
  void addInfo(const char* label, std::string value);
  void paginate();
  int contentTop() const;
  int contentBottom() const;
  int pageEnd() const;
  void showPage(int page);

  bool installed() const;
  std::string primaryLabel() const;
  bool primarySolid() const;
  void primaryAction();
  void confirmUninstall();
  void launch();

  void drawHero(int top);
  void drawBlock(const Block& block, int top);

  AppStoreSession& session_;
  std::string id_;
  bool builtin_ = false;
  bool mine_ = false;
  std::string title_;
  std::string qrUrl_;
  std::vector<Block> blocks_;
  std::vector<int> pageStart_{0};  // first block of each page
  std::vector<std::pair<const char*, std::string>> info_;
  static constexpr int kStats = 3;
  std::pair<const char*, std::string> stats_[kStats];  // the hero's strip: label, value
  ::Rect primaryRect_;
  ::Rect uninstallRect_;  // width 0 when there is no 卸载
  int page_ = 0;
  Focus focus_ = Focus::Primary;
  bool qrPainted_ = false;  // the QR on screen got its clean (HALF) refresh
};
