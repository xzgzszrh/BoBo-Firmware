/* Private launch intent of the pinned official music build. NOT a host symbol,
 * API level or capability bit. The host ignores the intent from any other ELF.
 * No owner, path, address or callback crosses this boundary. */
#pragma once
#define MUSIC_PICKER_V2 "bobo.official-music.picker/2"
/* Incoming labels are read-only, valid until app_main returns. */
enum {
  MUSIC_ARG_MARKER = 2,
  MUSIC_ARG_TITLE,
  MUSIC_ARG_SYSTEM,
  MUSIC_ARG_SYSTEM_HINT,
  MUSIC_ARG_CLASSIC,
  MUSIC_ARG_CLASSIC_HINT,
  MUSIC_PICKER_ARGC
};
#define MUSIC_OPEN_PICKER 0x4d5001
