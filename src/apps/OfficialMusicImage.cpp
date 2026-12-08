#include <I18n.h>
#include <sdkconfig.h>

#include "OfficialMusic.h"

namespace apps::officialmusic {
LaunchArgs::LaunchArgs(char* id, char* dir, bool verified) {
  argv[0] = id;
  argv[1] = dir;
  if (!verified) return;
  // The ELF entry ABI uses char**; only the reviewed chooser receives these read-only labels.
  argv[MUSIC_ARG_MARKER] = const_cast<char*>(MUSIC_PICKER_V2);
  argv[MUSIC_ARG_TITLE] = const_cast<char*>(tr(STR_MUSIC_TITLE));
  argv[MUSIC_ARG_SYSTEM] = const_cast<char*>(tr(STR_MEDIA_PLAYER));
  argv[MUSIC_ARG_SYSTEM_HINT] = const_cast<char*>(tr(STR_MUSIC_BACKGROUND_HINT));
  argv[MUSIC_ARG_CLASSIC] = const_cast<char*>(tr(STR_MUSIC_CLASSIC));
  argv[MUSIC_ARG_CLASSIC_HINT] = const_cast<char*>(tr(STR_MUSIC_FOREGROUND_HINT));
  argc = MUSIC_PICKER_ARGC;
}

bool matchesImage(std::string_view installedId, const uint8_t (&digest)[32]) {
  if (installedId != "music") return false;
  // Firmware-owned allowlist, NOT an integrity hash supplied by the store/SD.
  // Pin changes require reviewing the music sources and both final stripped images.
#if CONFIG_IDF_TARGET_ESP32S3
  constexpr char pinned[] = "5a86819a20726837ee084892bbd25f96124a8b9a89bc8cb00a8aedcb764b9d35";
#elif CONFIG_IDF_TARGET_ESP32S31
  constexpr char pinned[] = "7bbae1fd9c85c5cf7202d9971781ed91a06d4637bde42d84f2a535f034e19d4c";
#elif defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // music 0.2.1 (app-sdk/apps/music), python app-sdk/build.py --target sf57: SiFli SDK
  // arm-none-eabi-gcc 14.2.1, 102,620 B; two builds byte-identical.
  constexpr char pinned[] = "765e385afbe5b4324873c1332189eefa41e80eb963d67c316cd36750e21515e6";
#else
  return false;
#endif
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32S31 || (defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI)
  constexpr char hex[] = "0123456789abcdef";
  static_assert(sizeof(pinned) == 65);
  for (size_t i = 0; i < sizeof(digest); ++i)
    if (hex[digest[i] >> 4] != pinned[2 * i] || hex[digest[i] & 15] != pinned[2 * i + 1]) return false;
  return true;
#endif
}
}  // namespace apps::officialmusic
