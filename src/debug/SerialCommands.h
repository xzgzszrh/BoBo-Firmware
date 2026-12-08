#pragma once

class GfxRenderer;
class MappedInputManager;

namespace serialcommands {
// Runs one USB-serial debug command: `cmd` is the line after its "CMD:" prefix.
// External tooling depends on the command names and their output lines.
// Returns true when the command counts as user activity (resets auto-sleep).
bool handle(const char* cmd, GfxRenderer& renderer, MappedInputManager& mappedInput);
}  // namespace serialcommands
