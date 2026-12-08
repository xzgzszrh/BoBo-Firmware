#pragma once

// System gestures over a light app (app-sdk/docs/API7.md §3). One definition
// for the firmware (LuaAppActivity::backEdgeFraction, read by ActivityManager
// into MappedInputManager every loop) and the PC simulator (luasim swipe).
// Fractions of the logical screen size a swipe must START in to belong to the
// system; geometry is freeink::ui::edgeSwipe. Freestanding: no platform types.
namespace lightapp {

// Back = a right swipe starting in the leftmost 5 % of the screen width
// (24 px on the 3.97", 34 px on the 4.7"), narrowed from the system's 25 % so
// full-screen swipe games (2048) keep the rest of the screen. The physical
// Back key, the header back tap and long Back are unchanged.
inline constexpr float kBackEdgeFrac = 0.05f;

}  // namespace lightapp
