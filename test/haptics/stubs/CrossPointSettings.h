#pragma once
#include <cstdint>
struct CrossPointSettings {
  enum { VIBRATION_OFF = 0, PREV_NEXT = 0, NEXT_PREV = 1, SIDE_BUTTONS_DISABLED = 2, NEXT_NEXT = 3, PREV_PREV = 4 };
  enum class SHORT_PWRBTN { PWR_CONFIRM, PWR_IGNORE };
  int vibration = 1;
  uint8_t hapticIntensity = 1;
  uint8_t frontButtonBack = 0, frontButtonConfirm = 1, frontButtonLeft = 2, frontButtonRight = 3;
  bool frontButtonFollowOrientation = false;
  int sideButtonLayout = PREV_NEXT;
  enum { PLAYBACK_KEYS_PAGE, PLAYBACK_KEYS_VOLUME };
  uint8_t backgroundPlaybackKeys = PLAYBACK_KEYS_PAGE;
  uint8_t homeButtonTapAction = 0, homeButtonDoubleTapAction = 1, homeButtonLongPressAction = 0;
  SHORT_PWRBTN shortPwrBtn = SHORT_PWRBTN::PWR_IGNORE;
  unsigned long getPowerButtonDuration() const { return 500; }
};
inline CrossPointSettings settings;
#define SETTINGS settings
