#pragma once
// The production GfxRenderer (lib/GfxRenderer primitives, verbatim) over a host
// framebuffer of the board's panel, with the board's built-in UI and digits
// fonts (lib/EpdFont/builtinFonts, inflated with lib/uzlib) behind the text
// API. See run_tests.py.
#include <GfxRenderer.h>

#include <cstdint>
#include <string>
#include <vector>

struct HostPanel {
  HostPanel();
  HostPanel(const HostPanel&) = delete;
  HostPanel& operator=(const HostPanel&) = delete;
  int width() const { return renderer.getScreenWidth(); }
  int height() const { return renderer.getScreenHeight(); }
  // Logical (portrait) pixel is black.
  bool ink(int x, int y) const;
  // Black pixels inside [x, x + w) x [y, y + h).
  int inkIn(int x, int y, int w, int h) const;
  // 8-bit grayscale PNG of the logical screen.
  void writePng(const std::string& path) const;

  HalDisplay display;
  std::vector<uint8_t> fb;
  GfxRenderer renderer;
};
