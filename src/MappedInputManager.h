#pragma once

#include <bobo/input.h>

#include "services/BoardButtonMap.h"
#include "util/HomeButtonInput.h"

class GfxRenderer;
namespace freeink {
namespace ui {
enum class ScreenEdge : uint8_t;
}
}  // namespace freeink

class MappedInputManager {
 public:
  enum class Button {
    Back,
    Confirm,
    Left,
    Right,
    Up,
    Down,
    Power,
    PageBack,
    PageForward,
    NavNext,
    NavPrevious,
    ScreenLeft,
    ScreenRight,
    ScreenUp,
    ScreenDown
  };
  enum class SwipeDir { None, Left, Right, Up, Down };

  struct Labels {
    const char* btn1;
    const char* btn2;
    const char* btn3;
    const char* btn4;
  };

  MappedInputManager(bobo::input::Device& gpio, const GfxRenderer& renderer);

  // Main loop ONLY, instead of update(). Pass the currently detached, audible
  // session (zero otherwise); reserve lock/wake, control center, exclusive USB
  // and raw remap capture. Returns one signed volume step, never a page event.
  int8_t updateWithPlaybackButtons(uint32_t backgroundSession, bool systemPriority) const;

  // Blocking transfer loops pump physical input themselves. Defer configured
  // Home-key actions so the next main-loop pass can dispatch them, while the
  // current action remains available for immediate Home cancellation.
  void update(bool deferHomeButtonAction = false) const;
  static void injectTap(int x, int y);
  static void injectLongTap(int x, int y);
  // Replays a buffered non-tap release edge (drag/swipe end) as
  // wasScreenTouchReleased() during the replay pass.
  static void injectTouchEnd();
  // A swipe from (sx, sy) to (ex, ey) in logical coords (serial SWIPE:, a swipe
  // buffered during a render): every swipe query of the frame reads it.
  static void injectSwipe(int sx, int sy, int ex, int ey);
  static void beginReplay(uint32_t heldMs, bool longPress = false);
  static bool replaying();
  static void endReplay();
  // feedback=false: the physical press it stands for already buzzed.
  static void injectButtonPress(Button button, bool feedback = true);
  static void injectButtonRelease(Button button);

  // Buffering is sampling, not accepting a Back action; pass feedback=false there.
  bool wasPressed(Button button, bool feedback = true) const;
  bool wasReleased(Button button, bool feedback = true) const;
  // One-shot threshold event while the button is down; consumes its release.
  bool wasLongPressed(Button button, unsigned long thresholdMs) const;
  bool consumeSuppressedRelease() const;
  bool isPressed(Button button) const;
  bool hasTouch() const;
  bool wasScreenTapped(int& x, int& y) const;
  bool wasScreenTouchDown(int& x, int& y) const;
  // One-shot long-press from the SDK touch classifier, fired WHILE the finger
  // is still down (stationary contact held past the SDK threshold). Consuming
  // it suppresses the remainder of the contact — its continued hold and its
  // release edge — so the ensuing finger lift can't also tap-dismiss the popup
  // the long-press opened. The SDK owns that latch and self-clears it once the
  // contact ends.
  bool wasScreenLongPress(int& x, int& y) const;
  bool wasHeaderBackLongPress() const;
  bool isScreenTouchHeld(int& x, int& y) const;
  // Raw release edge, also true when the contact ended in a swipe or drag-off
  // (which wasScreenTapped never reports). InputSnapshot builders forward it
  // off-target so FreeInkUI routing clears its pressed-element state.
  bool wasScreenTouchReleased() const;
  bool wasTapInRect(int x, int y, int width, int height) const;

  // Combined touch interaction for a band of equal rows with caller-supplied
  // geometry — the shared hit-test for lists the theme helpers above do not
  // cover (custom row heights, option prompts, menus). Down = a held
  // tap-candidate is on a row (update the selection highlight); Tap = a tap
  // released on one (activate). rowHeight limits the hit to the top rowHeight
  // px of each step (0 = the full step, no gap band).
  enum class RowTouch : uint8_t { None, Down, Tap };
  RowTouch rowTouch(int& row, int top, int rowStep, int rowCount, int xStart = 0, int xEnd = INT32_MAX,
                    int rowHeight = 0) const;
  // Horizontal variant for side-by-side button pairs (confirmation prompts).
  RowTouch colTouch(int& col, int left, int colStep, int colCount, int yStart, int yEnd, int colWidth = 0) const;

  SwipeDir wasSwipe() const;
  // Same, plus where the contact started (and ended), in logical screen coords.
  SwipeDir wasSwipe(int& startX, int& startY) const;
  SwipeDir wasSwipe(int& startX, int& startY, int& endX, int& endY) const;
  // Back = left-to-right swipe anchored at the left edge. Public so swipe-mode
  // page turns (reader) can exclude it from a plain SwipeDir::Right.
  bool wasBackGesture() const;
  // Width of that left band as a fraction of the screen width; negative = the
  // SDK default (fui::EDGE_SWIPE_SIDE_FRAC, 25 %). ActivityManager sets it from
  // the current screen (Activity::backEdgeFraction) at the start of every loop.
  void setBackEdgeFraction(const float frac) const { backEdgeFrac = frac; }
  // Both of the current screen's Back bands: the left one's width (above) and whether a
  // flat swipe from the right edge counts too (Activity::rightEdgeBack, util/EdgeBack.h).
  void setBackEdges(const float frac, const bool rightEdge) const {
    backEdgeFrac = frac;
    rightEdgeBack = rightEdge;
  }
  // Home-key boards use a short Home-key tap to exit; their bottom-edge swipe
  // is intentionally unused. Other boards retain the bottom-edge Home gesture.
  // The reader menu remains on its existing top-edge gesture and middle tap.
  bool wasHomeGesture() const;
  // Configured one-frame action, independent of the gesture that triggered it.
  HomeButtonAction homeButtonAction() const { return homeAction; }
  void resetHomeButtonInput() const {
    homeButtonInput.reset();
    deferredHomeAction = HomeButtonAction::Ignore;
  }
  bool wasMenuGesture() const;
  // Bottom-edge up-swipe as the reader-menu gesture (SHOW_READER_MENU's Swipe
  // Up option). Only meaningful on home-key boards, where Home lives on the
  // key and the bottom edge is free; elsewhere the same swipe is the Home
  // gesture and this returns false.
  bool wasReaderMenuSwipeUp() const;
  // Top-edge down-swipe opens the light panel when the active board actually
  // has a frontlight. ActivityManager consumes it before activity input.
  bool wasLightPanelGesture() const;
  bool wasTopEdgeDownSwipe() const;
  unsigned long getHeldTime() const;
  // Swallows the release edge of a key whose press was consumed by a global
  // handler, so the screen underneath does not act on it. No-op when the key
  // is not physically held (a one-frame mapped action has no later release).
  void swallowRelease(Button button) const {
    if (isPressed(button)) suppressNextRelease(button);
  }
  const GfxRenderer& getRenderer() const { return renderer; }
  Labels mapLabels(const char* back, const char* confirm, const char* previous, const char* next) const;
  // Maps four screen-direction labels onto the two physical front-button roles
  // using the same live-orientation transform as ScreenLeft/Right/Up/Down.
  Labels mapDirectionalLabels(const char* back, const char* confirm, const char* left, const char* right,
                              const char* up, const char* down) const;
  // Returns the raw front button index that was pressed this frame (or -1 if none).
  int getPressedFrontButton() const;
  // Raw index of the board's dedicated, system-reserved AI key (-1: none).
  // It always maps to Confirm, whatever the front-button remap says.
  static int reservedAiKey();

  // API 8: the key claim of the app screen in front,
  // set by ActivityManager every pass (owner 0 = none: every key is the system's). Applied by the
  // next scan through ButtonService's App scene; any change of owner takes the keys back first.
  void setAppClaim(uint32_t owner, bobo::svc::ButtonMask keys, bobo::svc::GestureMask gestures) const;
  // A gesture of a sampled key the app owns (Up/Down); false when none is waiting.
  bool takeAppButton(uint32_t owner, bobo::svc::ButtonEvent& out) const;
  // The board's offer (main.cpp, once the input device has started; nothing is lent before).
  void configureAppLending(const bobo::input::Caps& caps) const;
  // The board's offer and the current lending (ButtonService is the arbiter; any task may read
  // the offer, which is fixed at start).
  const bobo::svc::ButtonService& buttonPolicy() const { return buttons; }
  // Which page role a side key plays under the user's 侧键翻页 setting: -1 back, +1 forward.
  int sidePageRole(bool upKey) const;
  // True when ButtonService samples Up/Down on this board (takeAppButton delivers them); else the
  // app screen classifies their mapped edges itself, like Confirm.
  bool sideKeysSampledForApps() const { return sideKeysSampled; }
  const bobo::svc::BoardButtonMap& logicalButtonMap() const { return logicalMap; }
  // Non-sampled edges after system arbitration: front roles, metalio cover keys (not the
  // already-classified rocker), or edge-only board drivers. No synthetic power/home confirm.
  struct AppEdges { bool pressed, released, held; };
  AppEdges hostedAppEdges(Button button) const;
  uint32_t appInputEpoch(uint32_t owner) const { return owner && owner == sceneOwner && !appBlocked ? appEpoch : 0; }

  // True when the control axis is flipped relative to the physical buttons: always on touch boards,
  // or when button-only boards opt in, while the screen is currently INVERTED / LANDSCAPE_CCW.
  [[nodiscard]] bool isNavDirectionSwapped() const;

 private:
  bobo::input::Device& gpio;
  // Logical-to-physical button mapping depends on what the user is actually looking at: when the
  // screen is rendered rotated, the directional buttons must flip to match. The renderer is the only
  // authority on the *live* orientation (the reader rotates it and restores portrait on exit), so we
  // read it here instead of CrossPointSettings.orientation, which is just the persisted reader
  // preference and stays "rotated" even while portrait UI like home/settings is on screen.
  const GfxRenderer& renderer;

  Button mapScreenDirection(Button button) const;
  Labels mapFrontLabels(const char* back, const char* confirm, const char* left, const char* right) const;
  bool mapButton(Button button, bool (bobo::input::Device::*fn)(uint8_t) const) const;
  // SDK edge classification (fui::edgeSwipe) + the shared decode/held-time
  // bookkeeping; the wrappers below give each edge its board meaning.
  bool wasEdgeSwipe(freeink::ui::ScreenEdge edge, float edgeFrac = -1.0f) const;
  bool wasBottomEdgeUpSwipe() const;
  // Fetch the pending swipe (if any) and map both endpoints to logical screen coords
  bool decodeSwipe(int& sx, int& sy, int& ex, int& ey) const;
  // The swipe half of wasBackGesture: the left band, and the right edge where the screen allows it.
  bool wasBackSwipe() const;
#if FREEINK_CAP_TOUCH
  bool wasPowerConfirmClick() const;
#endif
  void feedbackHeaderBackTap() const;
  mutable bool headerBackFeedbackFired = false;
  void rememberTouchHeldTime() const;
  void suppressNextRelease(Button button) const;

  int8_t updateScan(uint32_t session, bool priority, bool deferHome) const;
  int8_t routePlaybackButtons(uint32_t session, bool priority) const;
  mutable bobo::svc::ButtonService buttons;
  mutable uint32_t appOwner = 0, sceneOwner = 0;
  mutable bobo::svc::ButtonMask appKeys = 0;
  mutable bobo::svc::GestureMask appGestures = 0;
  mutable bool appClaimPending = false;
  mutable bool sideKeysSampled = false, appBlocked = true;
  mutable uint32_t appEpoch = 1;
  mutable bobo::svc::BoardButtonMap logicalMap{};
  mutable uint32_t playbackSession = 0;
  mutable bobo::svc::ButtonMask capturedDown = 0;
  mutable uint8_t hiddenPhysical = 0;  // HAL bits hidden from mapped queries this frame only
  mutable bool physicalArmed = false, previousScanPending = false;
  mutable bool visibleHeld = false, filteredHold = false;
  mutable uint32_t visibleStart = 0, visibleDuration = 0;

  mutable HomeButtonInput homeButtonInput;
  mutable HomeButtonAction homeAction = HomeButtonAction::Ignore;
  mutable HomeButtonAction deferredHomeAction = HomeButtonAction::Ignore;
  mutable bool touchHeldOverrideValid = false;
  mutable unsigned long touchHeldOverrideMs = 0;
  mutable unsigned long touchHeldOverrideAt = 0;
  mutable uint16_t longPressFiredButtons = 0;
  mutable uint16_t suppressedReleaseButtons = 0;
  mutable float backEdgeFrac = -1.0f;  // setBackEdgeFraction
  mutable bool rightEdgeBack = false;  // setBackEdges
};
