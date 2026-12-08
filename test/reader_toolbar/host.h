#pragma once

#include <FreeInkApp.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace fui = freeink::ui;

// Record the firmware's paint calls. Page ink is supplied independently: a
// repaint on top of chrome must not try to re-measure the simulated page.
class GfxRenderer : public fui::DrawTarget {
 public:
  fui::DeviceContext device;
  std::vector<fui::Rect> glyphs;
  std::vector<std::pair<fui::Rect, fui::Color>> fills;
  std::vector<fui::Rect> frames;
  fui::Rect title{};
  fui::FontId titleFont{};
  std::vector<bool> ink;
  int getScreenWidth() const { return device.width; }
  int getScreenHeight() const { return device.height; }
  bool rowHasInk(int y, int, int) const { return ink.at(y); }
  int16_t lineHeight(fui::FontId font) const override { return font == 2 ? 35 : 29; }
  fui::Size measureText(fui::FontId, const char* s, fui::TextStyle) const override {
    return {static_cast<int16_t>(s ? strlen(s) * 8 : 0), 29};
  }
  void fill(fui::Rect r, fui::Paint p, uint8_t, uint8_t) override { fills.emplace_back(r, p.color); }
  void stroke(fui::Rect r, fui::Paint p, uint8_t w, uint8_t, uint8_t) override {
    if (r.x == 0 && r.width == device.width && w >= 1 && p.color == fui::Color::Black) frames.push_back(r);
  }
  void line(fui::Point, fui::Point, uint8_t, fui::Paint) override {}
  void triangle(fui::Point, fui::Point, fui::Point, fui::Paint) override {}
  struct Text {
    fui::Rect rect;
    std::string s;
    fui::Color color;
  };
  std::vector<Text> texts;
  void text(fui::Rect r, const char* s, fui::TextStyle style) override {
    texts.push_back({r, s ? s : "", style.color});
    if (s && !strcmp(s, "Book")) {
      title = r;
      titleFont = style.font;
    }
  }
  void bitmap(fui::Rect r, fui::BitmapRef b, fui::BitmapMode mode, fui::Paint, fui::Rotation) override {
    // Center does NOT scale the bitmap merely because the destination grew.
    if (mode == fui::BitmapMode::Center) { r.width = b.width; r.height = b.height; }
    glyphs.push_back(r);
  }
};

struct MappedInputManager { fui::InputSnapshot snap{}; };
namespace freeink::ui { using GfxRendererTarget = ::GfxRenderer; }
#include "components/UiAppHost.h"  // actual app type and interaction budget

inline UiAppHost::UiAppHost(const GfxRenderer& g) : uiTarget(g), app(uiTarget, g.device) {}
inline void UiAppHost::renderUi() { app.render(); }
inline void UiAppHost::resetUi() {}
inline UiAppHost::TouchRoute UiAppHost::routeTouch(const MappedInputManager& i, bool, bool) {
  TouchRoute touch;
  touch.routed = true;
  touch.snap = i.snap;
  touch.event = app.route(i.snap);
  return touch;
}

struct UITheme {
  struct Metrics { int listRowHeight = 40; };
  static UITheme& getInstance() { static UITheme t; return t; }
  Metrics getMetrics() const { return {}; }
};
enum class StrId { STR_WRUI_AUTO_OFF, STR_WRUI_AUTO_ON, STR_WRUI_SHAKE_OFF, STR_WRUI_SHAKE_ON,
                   STR_WRUI_FONT_SETTINGS, STR_WRUI_INDENT, STR_WRUI_RULED };
struct HostI18n { const char* get(StrId) const { return "label"; } };
inline HostI18n I18N;
