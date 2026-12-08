#include "DisplayAnim.h"

// Panels without the animation path (ESP32 boards): nothing animates, callers refresh as before. A platform that can
// defines these itself (SiFli: app/anim_sifli.cpp; this file is not in its source list).
namespace displayanim {

__attribute__((weak)) bool supported() { return false; }
__attribute__((weak)) bool available() { return false; }
__attribute__((weak)) bool begin(const GfxRenderer&) { return false; }
__attribute__((weak)) bool present(const GfxRenderer&) { return false; }
__attribute__((weak)) void end() {}

}  // namespace displayanim
