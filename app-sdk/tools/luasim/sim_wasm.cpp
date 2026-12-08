// C entry points of the WebAssembly build (luasim-core.wasm). The JavaScript wrapper
// app-sdk/tools/luasim-wasm/src/luasim.mjs is the public API; these are its plumbing.
// Strings returned stay valid until the next call on the same handle (or the next ls_* call for
// handle-less functions). Single-threaded: one module instance per worker.
#include <emscripten/emscripten.h>

#include <cstdint>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "SimRenderer.h"
#include "check_core.h"
#include "sim_core.h"

namespace {
struct Handle {
  luasim::Session session;
  std::string text;
  std::vector<uint8_t> png;
  Handle(const SimBoard& b, const uint8_t* ttf, size_t n, const luasim::SessionOptions& o) : session(b, ttf, n, o) {}
};
std::string g_text;
// The SD-card system font every later ls_new chains behind the UI faces (ls_set_system_font).
const uint8_t* g_systemFont = nullptr;
size_t g_systemFontBytes = 0;
}  // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE const char* ls_boards() {
  g_text = "[";
  for (size_t i = 0; i < 3; ++i) {
    const SimBoard& b = kSimBoards[i];
    g_text += (i ? "," : "") + std::string("{\"name\":") + luasim::jsonString(b.name) + ",\"label\":" + luasim::jsonString(b.label) +
              ",\"w\":" + std::to_string(b.panelH) + ",\"h\":" + std::to_string(b.panelW) +
              ",\"scale\":" + std::to_string(b.scalePercent / 100.0).substr(0, 4) + ",\"statusBar\":" + std::to_string(b.statusBar) +
              ",\"safe\":[" + std::to_string(b.insetL) + "," + std::to_string(b.insetT) + "," +
              std::to_string(b.panelH - b.insetL - b.insetR) + "," + std::to_string(b.panelW - b.insetT - b.insetB) + "]}";
  }
  g_text += "]";
  return g_text.c_str();
}

// The SD-card system font (BoBoSerifSC-Regular.ttf) for the sessions created after this call; ttf stays owned by
// the caller (luasim.mjs keeps it for the module's life). nullptr / 0: none (a board without it, debugging only).
EMSCRIPTEN_KEEPALIVE void ls_set_system_font(const uint8_t* ttf, const int bytes) {
  g_systemFont = bytes > 0 ? ttf : nullptr;
  g_systemFontBytes = bytes > 0 ? static_cast<size_t>(bytes) : 0;
}

// seedHi / seedLo: the 64-bit entropy seed (JS numbers cannot carry 64 bits).
EMSCRIPTEN_KEEPALIVE void* ls_new(const char* board, const uint8_t* ttf, const int ttfBytes, const char* locale,
                                  const uint32_t seedHi, const uint32_t seedLo) {
  const SimBoard* b = simBoard(board);
  if (!b) return nullptr;
  luasim::SessionOptions o;
  if (locale && *locale) o.locale = locale;
  o.seed = (static_cast<uint64_t>(seedHi) << 32) | seedLo;
  o.systemFont = g_systemFont;
  o.systemFontBytes = g_systemFontBytes;
  auto* h = new Handle(*b, ttf, static_cast<size_t>(ttfBytes), o);
  if (!h->session.ok()) {
    delete h;
    return nullptr;
  }
  return h;
}

EMSCRIPTEN_KEEPALIVE void ls_free(void* p) { delete static_cast<Handle*>(p); }

// permissions: comma-separated app.json names. source: main.lua bytes (sourceBytes long, may contain NUL
// only when invalid: the runtime rejects it like the device).
EMSCRIPTEN_KEEPALIVE void ls_set_app(void* p, const char* id, const char* permissions, const char* source,
                                     const int sourceBytes, const int api) {
  std::vector<std::string> perms;
  std::stringstream ss(permissions ? permissions : "");
  std::string s;
  while (std::getline(ss, s, ',')) if (!s.empty()) perms.push_back(s);
  static_cast<Handle*>(p)->session.setApp(id ? id : "app", perms, std::string(source, static_cast<size_t>(sourceBytes)), api);
}

EMSCRIPTEN_KEEPALIVE const char* ls_start(void* p) {
  auto* h = static_cast<Handle*>(p);
  h->text = h->session.start();
  return h->text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* ls_command(void* p, const char* line) {
  auto* h = static_cast<Handle*>(p);
  h->text = h->session.command(line ? line : "");
  return h->text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* ls_stop(void* p) {
  auto* h = static_cast<Handle*>(p);
  h->text = h->session.stop();
  return h->text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char* ls_summary(void* p) {
  auto* h = static_cast<Handle*>(p);
  h->text = h->session.summary();
  return h->text.c_str();
}
EMSCRIPTEN_KEEPALIVE int ls_width(void* p) { return static_cast<Handle*>(p)->session.width(); }
EMSCRIPTEN_KEEPALIVE int ls_height(void* p) { return static_cast<Handle*>(p)->session.height(); }
EMSCRIPTEN_KEEPALIVE uint32_t ls_serial(void* p) { return static_cast<Handle*>(p)->session.frameSerial(); }
// Portrait rows, MSB first, (w + 7) / 8 bytes per row, bit 1 = ink.
EMSCRIPTEN_KEEPALIVE const uint8_t* ls_frame(void* p) { return static_cast<Handle*>(p)->session.shown().data(); }
EMSCRIPTEN_KEEPALIVE const uint8_t* ls_png(void* p, int* bytes) {
  auto* h = static_cast<Handle*>(p);
  h->png = h->session.png();
  *bytes = static_cast<int>(h->png.size());
  return h->png.data();
}
// The app's data folder as {"name":"content",...}.
EMSCRIPTEN_KEEPALIVE const char* ls_files(void* p) {
  auto* h = static_cast<Handle*>(p);
  h->text = "{";
  bool first = true;
  for (const auto& [k, v] : h->session.files()) {
    h->text += (first ? "" : ",") + luasim::jsonString(k) + ":" + luasim::jsonString(v);
    first = false;
  }
  h->text += "}";
  return h->text.c_str();
}
EMSCRIPTEN_KEEPALIVE void ls_put_file(void* p, const char* name, const char* data, const int bytes) {
  static_cast<Handle*>(p)->session.files()[name] = std::string(data, static_cast<size_t>(bytes));
}

// Static check (check_core.h): JSON report.
EMSCRIPTEN_KEEPALIVE const char* ls_check(const char* source, const int sourceBytes, const char* manifestJson,
                                          const char* apiJson) {
  g_text = luasim::checkSource(std::string(source, static_cast<size_t>(sourceBytes)), manifestJson ? manifestJson : "{}",
                               apiJson ? apiJson : "");
  return g_text.c_str();
}

}  // extern "C"
