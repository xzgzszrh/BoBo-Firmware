#pragma once

class GfxRenderer;
class MappedInputManager;

namespace media::podcast {
// Native navigation only. No ELF arguments, callback or return payload.
bool openBrowser(GfxRenderer& renderer, MappedInputManager& input);
}  // namespace media::podcast
