#pragma once

class GfxRenderer;

namespace pomodoro {

// Main loop, every pass: tick(), and when a phase ends the alert: a vibration,
// plus a short toast over a top-level tab (the Today page and the app redraw
// themselves; the reader and other screens stay undisturbed). True when a
// phase just ended, so the caller restarts the inactivity timer and the
// device stays awake a full timeout after it.
bool service(GfxRenderer& renderer);

}  // namespace pomodoro
