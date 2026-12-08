// preview.py: what ui::frost::frostScreen needs from the device side, for the host panel (its framebuffer is
// already black and white; scratch on the heap; no clock).
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <bobo/os.h>

#include <cstdlib>

uint8_t* GfxRenderer::getFrameBuffer() const { return frameBuffer; }
void GfxRenderer::flattenUiInk() const {}

HalMemory::PsramBuffer HalMemory::allocatePsram(const size_t bytes) {
  return PsramBuffer(static_cast<uint8_t*>(std::malloc(bytes)));
}
void HalMemory::PsramDeleter::operator()(uint8_t* p) const { std::free(p); }

namespace bobo::os {
uint32_t now_ms() { return 0; }
}  // namespace bobo::os
