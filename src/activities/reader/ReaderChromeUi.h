#pragma once

#include "ReaderChromeTargets.h"

class GfxRenderer;

// The reader's Books chrome and its cards, drawn with
// BoBo阅读's Books kit over the page already in the framebuffer. Drawing only: the reader hands a
// model in and gets the tap targets back (ReaderToolbarUi::route() maps them to its events).
// 1-bit, no animation; the reader pushes one refresh per change. Every card is fully enclosed:
// rounded on all four corners, inset from the screen edges, a 2 px outline.
//
//  - drawChrome: white bands, ✕ / title / 书签 on top, 目录 / the track / Aa below.
//  - drawThemeSheet / drawCustomSheet: 主题与设置 and 自定义 share one card over the lower page
//    (its top in a line gap, measureSheet); above it 主题与设置 has the frosted page (when the reader
//    frosts it), 自定义 the live preview, never frosted.
//  - drawTocCard, drawMenuCard, drawJumpCard, drawAlertCard, drawMoreCard: cards over a frosted page
//    (the reader frosts the framebuffer first, ui::frost).
namespace readerchrome {

// --- The toolbar ---------------------------------------------------------------------------------
struct ChromeModel {
  const char* title = nullptr;      // the book's title, SMALL, centred on top
  const char* chapter = nullptr;    // the chapter, under it
  const char* pageLabel = nullptr;  // "19 / 42 · 35%"
  int permille = 0;                 // book progress: the track's fill
  bool bookmarked = false;
  bool measure = false;  // a clean page: find the band edges anew
  int focus = -1;        // button cursor: 0 ✕, 1 书签, 2 目录, 3 Aa; -1 none (touch boards)
  // A comic (ComicReaderActivity): no 书签; the left button is 跳转 (|→, Hit::Contents), the right one
  // ⋯ (更多, Hit::More), not 目录 / Aa.
  bool comic = false;
};
inline constexpr int kChromeButtons = 4;

void drawChrome(const GfxRenderer& renderer, const ChromeModel& model, Edges& edges, Targets& targets);

// --- 主题与设置 -------------------------------------------------------------------------------------
inline constexpr int kThemeTiles = 6;
struct ThemeModel {
  const char* title = nullptr;  // 主题与设置
  const char* aside = nullptr;  // 本章还剩 15 页 / what the light became
  const char* names[kThemeTiles] = {};
  bool empty[kThemeTiles] = {};      // a slot never set: dashed, + over 长按设置
  bool badgeLight[kThemeTiles] = {}; // the theme sets the front light: a small sun
  bool badgeNight[kThemeTiles] = {}; // ... night mode: a small moon
  uint8_t weight[kThemeTiles] = {};  // the sample's weight: 0 regular, 1 bold
  const char* emptyHint = nullptr;   // 长按设置
  const char* editedMark = nullptr;  // 已改, under the tile in use when 自定义 changed it
  int theme = 0;                     // the tile framed heavy
  bool edited = false;
  int sampleFont = 0;                // the tiles' Aa (the 17 / 23 pt title face when loaded)
  bool light = false;                // a front light: its switch and the brightness row; else 旋转
  bool lightOn = false;
  bool night = false;
  int brightness = 0;  // 0..100
  const char* custom = nullptr;  // 自定义
  const char* more = nullptr;    // 更多
  bool measure = false;
  Hit focusHit = Hit::None;  // the button cursor's target (Hit + index), None on touch boards
  int focusIndex = 0;
  Hit pressed = Hit::None;   // Smaller / Larger: that half black, its A white (the tap landed)
};
void drawThemeSheet(const GfxRenderer& renderer, const ThemeModel& model, Edges& edges, Targets& targets);
// The sheet's top (edges.sheet) found in a gap between the clean page's text lines, without drawing: before
// the page is frosted, after which drawThemeSheet runs with measure false.
void measureSheet(const GfxRenderer& renderer, Edges& edges);

// --- 自定义 (and a slot being edited) -------------------------------------------------------------
enum class RowKind : uint8_t { Stepper, Toggle, Open, Segmented, Track };
struct CustomRow {
  RowKind kind = RowKind::Stepper;
  const char* label = nullptr;
  const char* value = nullptr;  // Stepper / Open / Track: what it is set to; Toggle: a note before the switch
  bool on = false;              // Toggle
  int permille = 0;             // Track
  const char* left = nullptr;   // Track: the end words (冷 / 暖), none for a plain track
  const char* right = nullptr;
  const char* segments[3] = {};  // Segmented
  int segmentCount = 0;
  int segment = 0;
};
inline constexpr int kMaxCustomRows = 8;
inline constexpr int kCustomTabs = 4;
struct CustomModel {
  bool slot = false;             // editing a slot: ✕ / the name with a pencil / 完成
  const char* title = nullptr;   // 自定义 / the slot's name
  const char* subtitle = nullptr;
  const char* restore = nullptr;  // 还原, after the subtitle (自定义, when something changed)
  const char* action = nullptr;   // 存为… / 完成
  const char* tabs[kCustomTabs] = {};
  int tab = 0;
  CustomRow rows[kMaxCustomRows];
  int rowCount = 0;
  const char* note = nullptr;  // a line or two under the rows
  Hit focusHit = Hit::None;
  int focusIndex = 0;
};
void drawCustomSheet(const GfxRenderer& renderer, const CustomModel& model, Edges& edges, Targets& targets);

// --- 目录 ----------------------------------------------------------------------------------------
enum class TocKind : uint8_t { Chapters, Bookmarks, Notes };
struct TocRow {
  const char* title = nullptr;
  const char* sub = nullptr;    // 书签 / 笔记: the chapter and the date
  const char* value = nullptr;  // the book percent
  const char* thought = nullptr;  // 笔记: the reader's own thought, under the quote
  uint8_t level = 0;            // 章节: nesting
  bool current = false;         // 章节: the one being read (inverted)
  bool selected = false;        // 书签 editing: ticked
  bool chevron = false;         // opens a screen of its own: a chevron at the right
};
inline constexpr int kTocRows = 16;
struct TocModel {
  const char* title = nullptr;     // the book
  const char* subtitle = nullptr;  // 故乡 · 本章 3/18 页 · 全书 33%
  const char* tabs[3] = {};
  int tabCount = 3;
  int tab = 0;
  TocKind kind = TocKind::Chapters;
  const char* rightAction = nullptr;  // 编辑 / 完成
  const char* leftAction = nullptr;   // 全选 (editing; else ✕)
  bool editing = false;
  TocRow rows[kTocRows];  // from the first row of this screen on
  int rowCount = 0;
  const char* addLabel = nullptr;  // 书签: 为当前页添加书签 (first screen only)
  const char* addValue = nullptr;
  bool addRemoves = false;         // the page has its mark: the row takes it off (⊖, not ⊕)
  const char* empty = nullptr;   // nothing in this tab
  const char* hint = nullptr;    // 长按书签：…
  bool morePages = false;        // a next screen
  bool earlierPages = false;     // a previous screen
  int page = 0, pages = 1;       // the dots at the right edge
  const char* percent = nullptr;  // footer: 33%
  int permille = 0;
  const char* jump = nullptr;    // 跳转
  const char* deleteLabel = nullptr;  // editing: 删除 N 个书签
  Hit focusHit = Hit::None;
  int focusIndex = 0;
};
// Returns how many of model.rows fit on this screen (those drawn).
int drawTocCard(const GfxRenderer& renderer, const TocModel& model, Targets& targets);
// The row box of a drawn row (drawMenuCard lifts it), from the last drawTocCard.
Box tocRowBox(int row);

// A held row's menu: the row lifted out of the (frosted) list as its own card, the menu under it.
struct MenuModel {
  Box row{};                    // where the row sits
  const char* title = nullptr;  // the row, drawn again inside its lifted card
  const char* sub = nullptr;
  const char* value = nullptr;
  const char* items[4] = {};
  int itemCount = 0;
  int danger = -1;  // the destructive item (heavy)
  Hit focusHit = Hit::None;
  int focusIndex = 0;
};
void drawMenuCard(const GfxRenderer& renderer, const MenuModel& model, Targets& targets);

// 跳转到: a percent of the book (a comic: a page).
struct JumpModel {
  const char* title = nullptr;  // 跳转到
  int percent = 0;
  int pages = 0;  // a comic: the value is `page` of these (1..pages, no %), the track runs over the pages
  int page = 0;
  int currentPermille = 0;           // where the reader is (a tick under the track)
  const char* currentLabel = nullptr;  // 现在 33%
  const char* lands = nullptr;   // the chapter it lands in
  const char* clear = nullptr;   // 清空
  const char* cancel = nullptr;  // 取消
  const char* go = nullptr;      // 跳转
  Hit focusHit = Hit::None;
  int focusIndex = 0;
};
void drawJumpCard(const GfxRenderer& renderer, const JumpModel& model, Targets& targets);

// A confirm card: title, message, two capsules (the last one solid).
struct AlertModel {
  const char* title = nullptr;
  const char* message = nullptr;
  const char* buttons[2] = {};
  int buttonCount = 2;
  Hit focusHit = Hit::None;
  int focusIndex = 0;
};
void drawAlertCard(const GfxRenderer& renderer, const AlertModel& model, Targets& targets);

// --- 更多 ----------------------------------------------------------------------------------------
enum class MoreIcon : uint8_t { None, Rotate, AutoTurn, Screenshot, Qr, Home, Trash, Sync, Gear, Marks, Cloud, Shelf };
struct MoreTile {
  const char* label = nullptr;
  MoreIcon icon = MoreIcon::None;
  bool on = false;  // a switch tile shown as on (inverted)
};
struct MoreRow {
  const char* label = nullptr;
  const char* value = nullptr;
  RowKind kind = RowKind::Open;  // Toggle (a switch), Open (a chevron), Stepper = a plain action
  bool on = false;
  bool strong = false;  // destructive
  MoreIcon icon = MoreIcon::None;
  uint8_t group = 0;    // rows of one group share a framed block
};
inline constexpr int kMoreTiles = 4;
inline constexpr int kMoreRows = 14;
struct MoreModel {
  const char* title = nullptr;  // 更多
  MoreTile tiles[kMoreTiles];
  int tileCount = 0;
  MoreRow rows[kMoreRows];
  int rowCount = 0;
  Hit focusHit = Hit::None;
  int focusIndex = 0;
};
void drawMoreCard(const GfxRenderer& renderer, const MoreModel& model, Targets& targets);

}  // namespace readerchrome
