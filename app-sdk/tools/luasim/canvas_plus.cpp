// src/apps/lua/LuaGfxCanvas.cpp compiled a second time as the 4.7" boards build it
// (FREEINK_DEVICE_METALIO_EINK4PLUS=1: the 45 px list icons and 54 px reader-menu icons of
// components/icons), in its own namespace so both versions link into one simulator. The canvas
// code itself is not changed; sim_core.cpp picks this one for the plus / sf57 boards.
#include <memory>

#include <BoboLua.h>

#undef FREEINK_DEVICE_METALIO_EINK4PLUS
#define FREEINK_DEVICE_METALIO_EINK4PLUS 1
#define apps apps_plus
#include "../../../src/apps/lua/LuaGfxCanvas.cpp"
#undef apps

#include "sim_canvas.h"

std::unique_ptr<bobolua::Canvas> makePlusCanvas(GfxRenderer& renderer, const int statusBar, const int scalePercent,
                                                const uint32_t keyMask) {
  apps_plus::lua::LuaGfxCanvas::Config cfg;
  cfg.statusBarHeight = statusBar;
  cfg.touch = true;
  cfg.keyMask = keyMask;
  cfg.scalePercent = scalePercent;
  return std::make_unique<apps_plus::lua::LuaGfxCanvas>(renderer, cfg);
}
