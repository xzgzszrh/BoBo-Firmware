#pragma once
// The two builds of the production canvas (src/apps/lua/LuaGfxCanvas): S3 (compiled normally) and the
// 4.7" one (canvas_plus.cpp: its compile-time icon set). Both draw through the same GfxRenderer code.
#include <BoboLua.h>

#include <cstdint>
#include <memory>

class GfxRenderer;

std::unique_ptr<bobolua::Canvas> makePlusCanvas(GfxRenderer& renderer, int statusBar, int scalePercent, uint32_t keyMask);
