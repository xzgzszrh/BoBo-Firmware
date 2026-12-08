#pragma once

#include <I18n.h>

#include <functional>
#include <string>

#include "ReaderChromeTargets.h"
#include "components/UiAppHost.h"
#include "components/lists/list.h"

class GfxRenderer;
class MappedInputManager;

// The reader menu's input and its FreeInkUI sheets, painted over the page that
// is already on screen.
//
//  - Chrome (2.5.5, the Apple Books reader: ReaderChromeUi): white bands with
//    solid black round buttons, ✕ / 书签 on top, 目录 / the progress track /
//    ⋯ at the bottom, and the 主题与设置 sheet. The reader draws them with the
//    Books kit into the tap targets beginChrome() hands out; route() maps them
//    onto this class's events, so the reader's toolbar input reads as before.
//  - Panel: a white bottom sheet with a title and a paged row list (name
//    left, value right): 目录 and the ⋯ action sheet. Its edge cuts no line:
//    when one crosses it, the page is wiped from the gap above it.
//
// EpubReaderActivity owns the state (which overlay, selection, row contents)
// and the physical-button handling; this class owns the sheets' layout, the
// tap targets FreeInkUI registers for them, and the translation of dispatched
// actions back into the small event set the reader acts on. Nothing here
// clears the screen: the page stays visible around the chrome.
class ReaderToolbarUi : public UiAppHost {
 public:
  enum class Event {
    None = 0,
    Dismiss = 1,
    Tool = 2,
    PrevChapter = 3,
    NextChapter = 4,
    Scrub = 5,
    Row = 6,
    Top = 7,     // top band button, value = TopButton
    Auto = 8,    // 开启 / 关闭自动翻页
    Shake = 13,  // 开启 / 关闭摇一摇翻页
    Chrome = 15,  // a Books-chrome target the toolbar events do not cover: value = readerchrome::Hit
  };
  // Event::Tool values. ToolBookmark: the chrome's 书签 (the toolbar's button cursor).
  enum Tool {
    ToolContents = 0,
    ToolText = 1,
    ToolMore = 2,
    ToolBack = 3,
    ToolNotes = 4,
    ToolProgress = 5,
    ToolBookmark = 6
  };
  // Event::Top values: 书签 and, for a 微信读书 book, its state buttons (the ⋯ sheet's first rows).
  enum TopButton { TopBookmark = 0, TopMarks = 1, TopCache = 2, TopShelf = 3 };

  struct Model {
    // false: white sheets with a black frame (2.5.5, the Books chrome); true:
    // the former black sheets.
    bool dark = false;
    // Measure the sheet's edge only on a clean page, never over chrome.
    bool pageClean = false;
    const char* panelTitle = nullptr;
    int itemCount = 0;
    int selectedIndex = -1;  // row the buttons' cursor sits on; -1 = none shown
    std::function<std::string(int)> rowText;
    std::function<std::string(int)> rowValue;
    void (*rowCheckbox)(void* ctx, int index, freeink::ui::ListItem& item) = nullptr;
    void* rowCheckboxContext = nullptr;
    // Button boards keep the theme's denser list row height (as every other
    // list does there); touch boards use FreeInkUI's finger-sized rows.
    bool denseRows = false;
  };

  struct Routed {
    Event event = Event::None;
    int value = 0;        // Tool: Tool value; Top: TopButton; Row: row index; Chrome: readerchrome::Hit
    int index = 0;        // Chrome: the target's index (a preset, a row)
    int permille = -1;    // Scrub / Chrome tracks: 0..1000 along the track
    bool routed = false;  // the gate was open and a touch frame was routed
    bool hold = false;    // Chrome: the target was held (a long press), not tapped
    int x = 0;            // touch position of the routed frame (logical px)
    int y = 0;
  };

  explicit ReaderToolbarUi(GfxRenderer& renderer);

  // Screen-entry reset + action wiring. Call once when the overlay opens.
  void begin();
  // What the next render() draws. The strings must stay alive until render()
  // returns; the row callbacks are invoked during render() for the visible rows.
  void setModel(const Model& model) {
    model_ = model;
    chromeMode_ = false;
  }
  // The Books chrome (ReaderChromeUi): the reader draws it into these targets;
  // the next render() publishes an empty FreeInkUI screen (touch routing stays
  // open) and route() answers from them. Kept here, off the render task's stack.
  readerchrome::Targets& beginChrome() {
    chromeMode_ = true;
    chrome_.clear();
    return chrome_;
  }
  // The targets last drawn (the button cursor steps over them).
  const readerchrome::Targets& chromeTargets() const { return chrome_; }
  // The chrome's band / sheet edges, measured on the clean page.
  readerchrome::Edges& chromeEdges() { return chromeEdges_; }
  // Paint into the framebuffer (no refresh, no clear). Run from the render task.
  void render();
  // Route one loop-task input frame; returns the action it mapped to, if any.
  Routed route(const MappedInputManager& input);
  // The chrome's button cursor `direction` buttons on from `tool`, wrapping:
  // ✕, 书签, 目录, ⋯ (buttons).
  static int stepTool(int tool, int direction);
  // The chrome's focus index (readerchrome::ChromeModel::focus) of a Tool value.
  static int chromeFocus(int tool);

  // Panel list selection/viewport, shared with the reader's input handling.
  // The same fui::ListNav the list-menu screens use: scrollBy() pages the
  // viewport (measured page size, no-op detection), the top/selected fields
  // are the live state, and buildPanel() syncs it into the list each build.
  freeink::ui::ListNav& nav() { return nav_; }
  // Rows one page holds, measured after the first render.
  int visibleRows() const { return nav_.pageRows(); }

 private:
  static void screenFn(UiScreen& screen, void* user);
  static void onAction(const freeink::ui::ActionEvent& event, void* user);
  void buildPanel(UiScreen& screen);
  // A panel's bottom sheet `height` tall, its free edge kept out of the text
  // lines of the page underneath.
  freeink::ui::Rect openSheet(UiScreen& screen, const freeink::ui::SheetProps& props, int16_t height);
  Routed routeChrome(const freeink::ui::InputSnapshot& snap);

  const GfxRenderer& gfx_;
  Model model_;
  Routed pending_;
  freeink::ui::ListNav nav_;
  readerchrome::Targets chrome_;
  readerchrome::Edges chromeEdges_;
  bool chromeMode_ = false;

  // Row window materialised for the visible page only (a contents list runs to
  // hundreds of entries; labels are copied here so ListItem can point at them).
  static constexpr int kMaxWindow = 16;
  std::string windowLabels_[kMaxWindow];
  std::string windowValues_[kMaxWindow];
  freeink::ui::ListItem windowItems_[kMaxWindow];
  // fui::ListProps embeds a 324-byte StyleSet: keep it off the stack
  // (AGENTS.md: locals stay under 256 bytes).
  freeink::ui::ListProps listProps_;
  freeink::ui::Rect pageIndicatorRect_{};
  // Measure once per clean page: the top of a sheet including its white
  // extension. Do not measure ink on top of old chrome.
  bool measureEdges_ = false;
  int sheetTop_ = -1;
  int sheetEdge_ = -1;
};
