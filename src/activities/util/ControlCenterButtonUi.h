#pragma once

#include "components/ButtonDevice.h"

#if BOBO_BUTTON_UI

#include <cstdint>

#include "ControlCenterUi.h"

// The control center on button boards (components/ButtonDevice.h):
// a page of focusable items instead of the touch
// sheet. The Wi-Fi tile and the switch tiles (超省电, night, orientation, refresh) come first, then the
// value rows under a section label, then a note on what the board lacks. The guide bar under it is the
// caller's (GUI.drawButtonHints).
//
// Focus: a ring around a tile, a thick outline on a row. A row being adjusted shows its value in a black
// pill between two arrows and a hint line under it.
//
// Geometry and drawing only: FrontlightPanelActivity owns the state, the input and the refresh policy.
// S3 units (ui::px): every button board is an S3-class screen.
namespace ui::cc {

// The page's items in focus (reading) order; the switches are tiles, the rest value rows.
enum class Item : uint8_t { Wifi, Saver, Night, Rotate, Refresh, FullRefresh, AutoSleep, SleepScreen };
constexpr bool isRow(const Item item) { return item >= Item::FullRefresh; }
inline constexpr Item kPageItems[] = {Item::Wifi,    Item::Saver,       Item::Night,     Item::Rotate,
                                      Item::Refresh, Item::FullRefresh, Item::AutoSleep, Item::SleepScreen};
inline constexpr int kPageItemCount = static_cast<int>(sizeof(kPageItems) / sizeof(kPageItems[0]));

struct Entry {
  Item item = Item::Wifi;
  bool on = false;                    // a tile: black with white ink (switched on, connected)
  TileGlyph glyph = TileGlyph::Wifi;  // the Wi-Fi tile's glyph (Wi-Fi, off, 4G)
  const char* label = "";             // a tile's first line; a row's name
  const char* value = "";             // a tile's state line; a row's current value
};

struct Page {
  const char* title = "";
  const char* titleHint = "";  // small, right of the title (按 返回 关闭)
  uint8_t count = 0;
  Entry entries[kPageItemCount];
  const char* section = "";  // label above the value rows
  int focus = 0;             // index into entries
  bool adjusting = false;    // the focused row is being adjusted
  const char* adjustHint = "";
  const char* note = nullptr;  // under the rows (what the board lacks); dropped when there is no room
  // The 4G glyph (network/Cellular.h's drawGlyph), as Model::cellGlyph.
  void (*cellGlyph)(const GfxRenderer& renderer, int x, int y, int scale, bool black) = nullptr;
  int cellGlyphW = 0, cellGlyphH = 0;
};

// Clears the screen above `bottom` (the guide bar's top edge) and draws the page there: the status
// strip, the title, the tiles, the rows and the note.
void drawPage(const GfxRenderer& renderer, const Page& page, int bottom);

}  // namespace ui::cc

#endif  // BOBO_BUTTON_UI
