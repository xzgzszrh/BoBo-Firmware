#pragma once

#include <cstdint>

#include "audio/NowPlaying.h"
#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"

class GfxRenderer;

// The control center sheet, v7 (numbers from the pixel
// mockups):
// a date + settings header, the Wi-Fi and headset tiles on either side of the centre line, five round
// keys (超省电模式, night, touch, landscape, ghost-cleanup refresh), up to three sliders, the now-playing card
// while a session exists, and one notice line when the WeRead progress needs attention. A slider's icon
// disc is a button of its own: the lamp on/off (brightness, warmth), mute (volume).
//
// Geometry and drawing only: FrontlightPanelActivity owns the state, the input and the refresh policy.
// It fills a Model, takes the Layout (its touch rects come from there) and draws. Values are
// "3.97 / 4.7" pairs (ui::pick). Plain types only: no Arduino or ESP-IDF here.
namespace ui::cc {

enum class Key : uint8_t { Saver, Night, Touch, Rotate, Refresh };
enum class Slider : uint8_t { Brightness, Warmth, Volume };
enum class TileGlyph : uint8_t { Wifi, WifiOff, Cellular, Headset };

constexpr int kMaxKeys = 5;
constexpr int kMaxSliders = 3;

struct Tile {
  bool on = false;  // black disc with a white glyph; outlined ring otherwise
  TileGlyph glyph = TileGlyph::Wifi;
  const char* line1 = "";  // body font: the network or headset name
  const char* line2 = "";  // small font: its state
};

struct Model {
  const char* date = "";  // title font, left of the settings icon
  bool headsetTile = true;  // false: the Wi-Fi tile takes the whole row
  Tile wifi;
  Tile headset;
  uint8_t keyCount = 0;
  Key keys[kMaxKeys] = {};
  bool keyOn[kMaxKeys] = {};
  uint8_t sliderCount = 0;
  Slider sliders[kMaxSliders] = {};
  uint8_t levels[kMaxSliders] = {};  // 0..100
  bool sliderOn[kMaxSliders] = {true, true, true};  // the icon disc: black, or a ring (lamp off, muted)
  bool volumeOnHeadset = false;      // the volume slider's glyph: headphones or speaker
  // The now-playing card, when non-null with a session (state != None).
  const nowplaying::Snapshot* np = nullptr;
  const char* sourceLabel = "";  // 音乐 / 电台 / 播客
  const char* outputName = "";   // the output chip: headset name or 扬声器
  const char* notice = nullptr;  // the notice line, when set
  // Draws the 4G glyph (bars + "4G") for a Cellular tile: network/Cellular.h's drawGlyph, passed in so
  // this file stays free of the network stack. Top-left at (x, y), kCellGlyphW x kCellGlyphH at scale 1.
  void (*cellGlyph)(const GfxRenderer& renderer, int x, int y, int scale, bool black) = nullptr;
  int cellGlyphW = 0, cellGlyphH = 0;
  // 3D (SETTINGS.controlCenter3d): the controls are raised white shapes without outlines, each over a soft shadow
  // (drawShadows), and the sheet casts one onto the page under its edge. Else outlined and flat, a rule at the edge.
  bool raised = false;
  // The sheet is already in the frame down to sheetBottom: white, with drawShadows' shadows when raised (the caller
  // keeps it baked for the layout). Else draw() clears it and, raised, draws the shadows itself.
  bool sheetLaid = false;
};

struct Layout {
  int width = 0, height = 0;
  bool columns = false;  // landscape: tiles, keys and sliders left; card and notice right
  Rect settings;       // touch rect of the header's settings icon
  Rect tiles[2];       // Wi-Fi, headset (width 0: absent)
  uint8_t keyCount = 0;
  Rect keyCells[kMaxKeys];  // touch cells
  int keyCx[kMaxKeys] = {};   // disc centres
  int keyCy = 0;
  uint8_t sliderCount = 0;
  Rect sliderTouch[kMaxSliders];
  Rect track[kMaxSliders];  // the drawn track (the level maps onto it)
  Rect sliderIcon[kMaxSliders];  // touch rect of the icon disc left of the track (a tap: on/off)
  bool card = false;
  Rect cardRect, chip, prev, play, next;
  bool notice = false;
  Rect noticeRect;
  int contentEnd = 0;     // bottom of the lowest module
  int contentBottom = 0;  // nominal sheet bottom: contentEnd + the bottom padding
};

// The sheet's lower edge and the search for a blank row of the page under it (mockup: the edge goes
// down to the next run of kSnapRows blank framebuffer rows, at most kSnapRange px, never up).
inline constexpr int kEdge = pick(2, 3);
inline constexpr int kSnapRows = kEdge + 6;
inline constexpr int kSnapRange = pick(48, 64);
inline constexpr int kSnapOffset = 2;  // the edge starts this far into the blank run

Layout layout(const GfxRenderer& renderer, const Model& model);
// Clears the sheet down to sheetBottom (status strip included) and draws everything in it, then the
// edge rule and the grabber.
void draw(const GfxRenderer& renderer, const Model& model, const Layout& layout, int sheetBottom);
// Level 0..100 for a touch at x on slider `index` (the track, with a dead band at each end).
uint8_t sliderLevel(const Layout& layout, int index, int x);

// Raised controls: the soft shadows under the tiles, keys, slider tracks, card and notice, drawn as sparse ink into
// the frame (the white sheet). They depend on the layout only, so the caller can bake them once per layout.
void drawShadows(const GfxRenderer& renderer, const Model& model, const Layout& layout);
// The same shapes in the same places (the shadows drawShadows made still fit).
bool sameShapes(const Layout& a, const Layout& b);

}  // namespace ui::cc
