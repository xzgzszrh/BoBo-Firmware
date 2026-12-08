#!/usr/bin/env python3
"""Generated sources of the simulator build (called by the Makefile; writes a file only when it changed).

    python3 gen_sources.py <root of the firmware tree> <gen dir>

- stubs/: the few platform headers the shared code includes (display HAL, logging, memory caps, bobo::os clock).
- gfx/: lib/GfxRenderer's headers and GfxRendererPrimitives.cpp copied next to stub Bitmap.h / FontCacheManager.h
  (quoted includes resolve beside the including file first), ScreenSize.inc and DrawGlyph.inc: the production
  GfxRenderer::getScreenWidth/Height and GfxRenderer::drawGlyphBitmap cut out of GfxRenderer.cpp /
  GfxRendererText.cpp verbatim.
- Memory/Memory.h: lib/Memory/Memory.h.
"""
import sys
from pathlib import Path

STUBS = {
    "HalDisplay.h": """#pragma once
#include <cstdint>
class HalDisplay {
 public:
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
  enum class GrayscaleMode { Overlay, Direct, Absolute };
  struct GrayscaleCapabilities {};
  static constexpr uint16_t DISPLAY_WIDTH = 800;
  static constexpr uint16_t DISPLAY_HEIGHT = 480;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;
  void drawImage(const uint8_t*, uint16_t, uint16_t, uint16_t, uint16_t) {}
};
""",
    "Logging.h": """#pragma once
#include <cstdio>
#define LOG_ERR(tag, ...) (std::fprintf(stderr, "[" tag "] " __VA_ARGS__), std::fputc('\\n', stderr))
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
""",
    "bobo/log.h": """#pragma once
#include <cstdio>
#define LOG_ERR(tag, ...) (std::fprintf(stderr, "[" tag "] " __VA_ARGS__), std::fputc('\\n', stderr))
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
#define BOBO_LOGE LOG_ERR
#define BOBO_LOGI(...) ((void)0)
#define BOBO_LOGD(...) ((void)0)
#define BOBO_LOGW(...) ((void)0)
""",
    "bobo/os.h": """#pragma once
#include <cstdint>
// Simulator: a counter instead of the clock, so glyph-cache ages (TtfEpdFont) never depend on wall time and
// every run renders the same.
namespace bobo::os {
inline uint32_t now_ms() { static uint32_t t = 0; return ++t; }
inline uint64_t now_us() { return static_cast<uint64_t>(now_ms()) * 1000u; }
}  // namespace bobo::os
""",
    "bobo/mem.h": """#pragma once
#include <cstddef>
#include <cstdint>
namespace bobo::mem {
constexpr uint32_t Internal = 1, Byte = 2, Psram = 4;
inline size_t largest_free_block(uint32_t) { return 64u << 20; }
inline size_t free_size(uint32_t) { return 64u << 20; }
}  // namespace bobo::mem
""",
    "MemoryManager.h": """#pragma once
#include <cstddef>
namespace freeink {
struct MemoryManager {
  static MemoryManager& instance() { static MemoryManager m; return m; }
  bool ensureFree(size_t) { return true; }
};
}  // namespace freeink
""",
    "esp_heap_caps.h": """#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdlib>
constexpr uint32_t MALLOC_CAP_INTERNAL = 1, MALLOC_CAP_8BIT = 2, MALLOC_CAP_SPIRAM = 4;
inline size_t heap_caps_get_largest_free_block(uint32_t) { return 64u << 20; }
inline size_t heap_caps_get_free_size(uint32_t) { return 64u << 20; }
inline void* heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
inline void heap_caps_free(void* p) { free(p); }
""",
}
GFX_STUBS = {
    "Bitmap.h": "#pragma once\nclass Bitmap {};\n",
    "FontCacheManager.h": """#pragma once
class FontCacheManager {
 public:
  bool isScanning() const { return false; }
};
""",
}


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth, end = 1, brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def write(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    data = text.encode("utf-8")
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)


PLACEHOLDER_CHECKER = """local json = ...
return {run = function() return json.encode({ok = true, issues = {}, summary = {}}) end}
"""


def c_literal(text):
    """A C++ expression for text (raw-literal chunks, adjacent literals concatenate)."""
    parts, step = [], 8000
    for i in range(0, len(text), step):
        chunk = text[i:i + step]
        assert ')LUASIM"' not in chunk
        parts.append('R"LUASIM(' + chunk + ')LUASIM"')
    return "\n".join(parts) if parts else '""'


def assets(root, gen, schema):
    """check_assets.inc: the checker's Lua sources, lua-api.json and what a device can draw: the embedded base font's
    characters followed by the SD-card system font's code point ranges (every shipped device has that font)."""
    here = root / "app-sdk/tools/luasim"
    ai = root / "app-sdk/ai"

    def text(path, fallback):
        return path.read_text(encoding="utf-8") if path.exists() else fallback

    items = [
        ("kCheckerLua", text(here / "checker/checker.lua", PLACEHOLDER_CHECKER)),
        ("kJsonLua", text(here / "checker/json.lua", "return {encode = function() return '{}' end, decode = function() return {} end}")),
        ("kLuaApiJson", (ai / schema).read_text(encoding="utf-8")),
        ("kBaseGlyphs", text(ai / "font-base-glyphs.txt", "") + "\n" + text(ai / "font-system-coverage.txt", "")),
    ]
    out = "// Generated by gen_sources.py: do not edit.\n"
    for name, value in items:
        out += f"static const char* const {name} =\n{c_literal(value)};\n"
    write(gen / "check/check_assets.inc", out)


def main():
    root, gen = Path(sys.argv[1]), Path(sys.argv[2])
    if len(sys.argv) > 3 and sys.argv[3] == "assets":
        assets(root, gen, sys.argv[4] if len(sys.argv) > 4 else "lua-api.json")
        return
    for name, text in STUBS.items():
        write(gen / "stubs" / name, text)
    gfx = gen / "gfx"
    for name in ("GfxRenderer.h", "GfxRendererInternal.h", "GfxRendererPrimitives.cpp", "InkCanvas.h", "GlyphBitmap.h"):
        write(gfx / name, (root / "lib/GfxRenderer" / name).read_text(encoding="utf-8"))
    for name, text in GFX_STUBS.items():
        write(gfx / name, text)
    write(gen / "Memory/Memory.h", (root / "lib/Memory/Memory.h").read_text(encoding="utf-8"))
    renderer = (root / "lib/GfxRenderer/GfxRenderer.cpp").read_text(encoding="utf-8")
    write(gfx / "ScreenSize.inc", "".join(function(renderer, s) for s in (
        "int GfxRenderer::getScreenWidth() const", "int GfxRenderer::getScreenHeight() const")))
    text = (root / "lib/GfxRenderer/GfxRendererText.cpp").read_text(encoding="utf-8")
    write(gfx / "DrawGlyph.inc", function(text, "void GfxRenderer::drawGlyphBitmap("))
    (gen / ".stamp").write_text("ok\n")


if __name__ == "__main__":
    main()
