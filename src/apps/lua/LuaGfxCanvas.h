#pragma once
// bobolua::Canvas on the system renderer (lib/GfxRenderer). Shared by the
// firmware (LuaAppActivity) and the PC simulator (app-sdk/tools/luasim), so
// simulator screenshots come from the same drawing code and fonts.

#include <BoboLua.h>

class GfxRenderer;

namespace apps::lua {

class LuaGfxCanvas final : public bobolua::Canvas {
 public:
  struct Config {
    int statusBarHeight = 0;
    bool touch = true;
    uint32_t keyMask = 0;
    int scalePercent = 100;
  };
  // gate(ctx) runs before every drawing call: false drops it (another screen
  // covers the app; it gets a redraw event when it is back).
  using Gate = bool (*)(void* ctx);

  LuaGfxCanvas(GfxRenderer& renderer, const Config& config, Gate gate = nullptr, void* gateCtx = nullptr)
      : renderer_(renderer), config_(config), gate_(gate), gateCtx_(gateCtx) {}

  void info(bobolua::ScreenInfo& out) override;
  void clear() override;
  void fill(int x, int y, int w, int h, bobolua::Ink ink, int radius) override;
  void frame(int x, int y, int w, int h, int lineWidth, bobolua::Ink ink, int radius) override;
  void line(int x1, int y1, int x2, int y2, int lineWidth, bobolua::Ink ink) override;
  void veil(int x, int y, int w, int h) override;
  void bitmap(const uint8_t* bits, int w, int h, int x, int y, bobolua::Ink ink, int scale) override;
  bool icon(const char* name, int x, int y, bobolua::Ink ink) override;
  int iconSize(const char* name) override;
  int text(bobolua::Font font, int x, int y, const char* utf8, bobolua::Ink ink, bool bold) override;
  int measure(bobolua::Font font, const char* utf8, bool bold) override;
  int lineHeight(bobolua::Font font) override;
  uint32_t missingGlyph(bobolua::Font font, const char* utf8) override;
  bool systemFont() override;

 private:
  bool open() { return !gate_ || gate_(gateCtx_); }

  GfxRenderer& renderer_;
  Config config_;
  Gate gate_;
  void* gateCtx_;
};

}  // namespace apps::lua
