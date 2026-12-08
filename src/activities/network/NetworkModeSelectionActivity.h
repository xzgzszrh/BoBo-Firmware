#pragma once

#include <BoardConfig.h>

#include "activities/Activity.h"
#include "components/UiAppHost.h"

// The entries of the 文件传输 grid. The result carries this value and
// CrossPointWebServerActivity branches on it: keep the order (new entries go
// at the end).
enum class NetworkMode { JOIN_NETWORK, CREATE_HOTSPOT, USB_DRIVE };

/**
 * NetworkModeSelectionActivity: the 文件传输 entry screen, a grid of large
 * tiles (one icon + a short name each, three to a row; further entries flow
 * onto the next rows):
 * - "Join a Network" - Connect to an existing WiFi network (STA mode)
 * - "Create Hotspot" - Create an Access Point that others can connect to (AP mode)
 * - "USB Drive" - Expose the SD card over USB (FREEINK_CAP_USB_MSC builds)
 *
 * Tap a tile, or move the focus with Left/Right (previous/next tile) and
 * Up/Down (the tile above/below) and press Confirm. On touch boards the focus
 * stays hidden until a button is used, so the first key press only shows it.
 *
 * onModeSelected() returns NetworkModeResult{mode}; Back returns a cancelled
 * result (onCancel()). The header stays on GUI.drawHeader for the battery
 * indicator.
 */
class NetworkModeSelectionActivity final : public Activity, private UiAppHost {
 public:
  explicit NetworkModeSelectionActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

#if FREEINK_CAP_USB_MSC
  static constexpr int MENU_ITEM_COUNT = 3;
#else
  static constexpr int MENU_ITEM_COUNT = 2;
#endif
  // Tiles per grid row.
  static constexpr int GRID_COLUMNS = 3;

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

  void onModeSelected(NetworkMode mode);
  void onCancel();

 private:
  static constexpr freeink::ui::ActionId ACTION_TILE = 1;

  static void screenTrampoline(UiScreen& screen, void* user);
  static void onTileEvent(const freeink::ui::ActionEvent& event, void* user);
  void buildScreen(UiScreen& screen);
  void activateIndex(int index);
  // Moves the button focus (and scrolls its row into view).
  void moveFocus(int index);
  // Focus targets for the four directions; both wrap around the grid.
  int horizontalTarget(int step) const;
  int verticalTarget(int step) const;
  static int rowCount() { return (MENU_ITEM_COUNT + GRID_COLUMNS - 1) / GRID_COLUMNS; }

  // Written by the loop, read by the render task (plain ints, as ListNav).
  int selected_ = 0;
  bool focusVisible_ = false;
  bool followFocus_ = true;
  // First grid row on screen: rows that do not fit scroll (swipe or focus).
  int topRow_ = 0;
  // Rows the last build fitted (render task writes, loop reads).
  int visibleRows_ = 1;
};
