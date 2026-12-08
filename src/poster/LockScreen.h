#pragma once

#include <cstdint>

class GfxRenderer;

// What the lock screen shows when the device sleeps with a screen in front
// (the app in front provides one, else 画报).
//   None    the screen has no lock screen of its own: 画报 decides.
//   System  the sleep-screen setting as it always was (the reader: cover,
//           Quick Resume, Today page...).
//   Custom  draw() paints the whole portrait frame into the framebuffer; the
//           sleep screen refreshes it. It runs after the screen has exited, so
//           it reads shared state (a service), never the activity.
struct LockScreen {
  enum class Kind : uint8_t { None, System, Custom };
  Kind kind = Kind::None;
  void (*draw)(const GfxRenderer& renderer) = nullptr;

  static LockScreen none() { return {}; }
  static LockScreen system() { return {Kind::System, nullptr}; }
  static LockScreen custom(void (*fn)(const GfxRenderer&)) { return {fn ? Kind::Custom : Kind::None, fn}; }
};
