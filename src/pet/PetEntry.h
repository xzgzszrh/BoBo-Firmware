#pragma once

class GfxRenderer;
class MappedInputManager;

namespace pet {
// Main loop only. The caller owns key routing and guards against duplicate navigation.
bool openPage(GfxRenderer& renderer, MappedInputManager& input);
}  // namespace pet
