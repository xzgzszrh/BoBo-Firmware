#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

#include "../../app-sdk/apps/music/src/system_player.h"

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace apps::officialmusic {
// Compare the digest of the exact in-memory image about to be relocated. No
// manifest, .source file, path lookup after verification or ELF import confers trust.
bool matchesImage(std::string_view installedId, const uint8_t (&sha256)[32]);
struct LaunchArgs {
  LaunchArgs(char* id, char* dir, bool verified);
  int argc = 2;
  char* argv[MUSIC_PICKER_ARGC + 1]{};
};
std::unique_ptr<Activity> makePicker(GfxRenderer& renderer, MappedInputManager& input);
}  // namespace apps::officialmusic
