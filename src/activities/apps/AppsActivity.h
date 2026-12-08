#pragma once

#include <cstdint>
#include <vector>

#include "activities/Activity.h"
#include "components/ButtonDevice.h"
#include "util/ButtonNavigator.h"

// 应用 tab: the apps in two sections, 内置应用 (firmware built-ins) and
// 已安装 (apps from the store or side-loaded, see apps/AppRegistry.h), paged
// when they do not fit. Braun draws each app as an ET66 round key
// (components/BraunKeys.h), the other themes as a rounded tile. Tap or Confirm
// opens an app; a long press on an installed app offers to uninstall it.
// Apps installed locally (导入, side-load, dev push) carry a 本地 badge, apps
// installed from the store's 我的应用 a 我的 badge.
class AppsActivity final : public Activity {
 public:
  AppsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  MainTab mainTab() const override { return MainTab::Apps; }
  // As Home, 事项 and 我的: input during a frame waits in ActivityManager's
  // queue; loop()'s render lock no longer holds the main loop for the whole
  // draw and refresh (~600 ms) on every redraw.
  bool buffersInputDuringRender() const override { return true; }
  bool ownsConfirmHold() const override { return buttonui::kEnabled; }

 private:
  struct Grid {
    int x, top, bottom, cellW, cellH, cols, tile, headerH;
  };
  // One band of a page: a section heading, a row of tiles (apps [first,
  // first + count)), or the note that no app is installed.
  struct Band {
    enum class Kind : uint8_t { Heading, Tiles, Empty } kind;
    int y = 0;
    int first = 0, count = 0;
    bool installed = false;
  };
  struct LoadedIcon {
    uint16_t w = 0, h = 0;
    std::vector<uint8_t> bits;
  };

  Grid grid() const;
  size_t appCount() const;
  size_t builtinCount() const;
  // Lays out every band and splits them into pages (headings never end a page).
  void layout();
  int pageOf(size_t index) const;
  int slotAt(int x, int y) const;  // app index under a tap, or -1
  void loadIcons();
  void drawTile(size_t index, int x, int y, const Grid& g, bool focused);
  void drawSourceBadge(const char* text, int right, int top);
  void launch(size_t index);
  void confirmUninstall(size_t index);
  void showPage(size_t page);

  std::vector<LoadedIcon> icons_;  // parallel to the registry list
  std::vector<std::vector<Band>> pages_;
  size_t page_ = 0;
  int selected_ = -1;  // button focus; -1 = none (touch use)
  ButtonNavigator navigator_;
};
