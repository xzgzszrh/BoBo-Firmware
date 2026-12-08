// Host test for the AI chat's tap routing (aitap::route, AiAssistantActivity) and the right-edge
// Back ported from the SiFli port (edgeback::rightEdgeBack, MappedInputManager::wasBackSwipe),
// checked against the production thumb-arc recognizer (src/components/ArcMenu.cpp) and the SDK's
// left-edge Back. From the repository root: sh test/touch_interrupt/run.sh
#include <FreeInkUICore.h>

#include <cstdio>
#include <cstdlib>

#include "activities/ai/AiTapRoute.h"
#include "components/ArcMenu.h"
#include "util/EdgeBack.h"

namespace {

int failures = 0;
void expect(const bool ok, const char* what, const int line) {
  if (!ok) {
    if (failures < 20) std::printf("FAIL line %d: %s\n", line, what);
    ++failures;
  }
}
#define EXPECT(cond) expect((cond), #cond, __LINE__)

using aitap::Action;

aitap::Tap tap(const bool live, const bool shown, const bool inCard, const bool undo = false, const bool primary = false,
               const bool dismiss = false) {
  aitap::Tap t;
  t.replyLive = live;
  t.liveShown = shown;
  t.inCard = inCard;
  t.onUndo = undo;
  t.onPrimary = primary;
  t.onDismiss = dismiss;
  return t;
}

void tapRouting() {
  // While the AI thinks or speaks, a tap anywhere interrupts it: in the card, outside it, on a pill.
  EXPECT(aitap::route(tap(true, true, true)) == Action::Interrupt);
  EXPECT(aitap::route(tap(true, true, false)) == Action::Interrupt);  // formerly: closed the chat
  EXPECT(aitap::route(tap(true, false, true)) == Action::Interrupt);  // a reply started after the frame
  EXPECT(aitap::route(tap(true, true, true, false, true)) == Action::Interrupt);
  EXPECT(aitap::route(tap(true, true, true, false, false, true)) == Action::Interrupt);
  // 撤销 keeps its pill even during a reply.
  EXPECT(aitap::route(tap(true, true, true, true)) == Action::Undo);
  // The reply ended meanwhile: the tap was meant for it, nothing else happens (not even a close).
  EXPECT(aitap::route(tap(false, true, false)) == Action::Swallow);
  EXPECT(aitap::route(tap(false, true, true, false, true)) == Action::Swallow);
  // Idle: as before - outside closes, the pills act, the card itself does nothing.
  EXPECT(aitap::route(tap(false, false, false)) == Action::Close);
  EXPECT(aitap::route(tap(false, false, true)) == Action::None);
  EXPECT(aitap::route(tap(false, false, true, true)) == Action::Undo);
  EXPECT(aitap::route(tap(false, false, true, false, true)) == Action::Primary);
  EXPECT(aitap::route(tap(false, false, true, false, false, true)) == Action::Close);
}

void rightEdgeBack(const int w, const int h) {
  const int band = static_cast<int>(w * edgeback::kBandFrac);
  // A flat leftward swipe from the right edge is Back; up or down a little too.
  EXPECT(edgeback::rightEdgeBack(w - 2, h / 2, w - 200, h / 2, w));
  EXPECT(edgeback::rightEdgeBack(w - band, h / 2, w - band - 200, h / 2 + 80, w));  // 0.40 slope
  EXPECT(!edgeback::rightEdgeBack(w - band, h / 2, w - band - 200, h / 2 + 90, w));  // 0.45: the limit
  EXPECT(edgeback::rightEdgeBack(w - 1, h / 3, w - 300, h / 3 - 120, w));
  // Outside the band, rightward, steep or vertical: not Back.
  EXPECT(!edgeback::rightEdgeBack(w - band - 2, h / 2, w - 200, h / 2, w));
  EXPECT(!edgeback::rightEdgeBack(w / 2, h / 2, 10, h / 2, w));  // a page swipe from mid-screen
  EXPECT(!edgeback::rightEdgeBack(w - 2, h / 2, w - 1, h / 2, w));
  EXPECT(!edgeback::rightEdgeBack(w - 2, h / 2, w - 200, h / 2 + 100, w));  // 0.50 slope
  EXPECT(!edgeback::rightEdgeBack(w - 2, h / 4, w - 2, h / 2, w));
  EXPECT(!edgeback::rightEdgeBack(w - 2, h / 2, w - 200, h / 2, 0));

  // Never both a right-edge Back and the right hand's thumb arc (which ActivityManager tries
  // first), nor the left-edge Back, for any swipe from the right third.
  int backs = 0;
  for (int sx = w * 2 / 3; sx < w; sx += 3)
    for (int sy = 0; sy < h; sy += 23)
      for (int ex = 0; ex < w; ex += 17)
        for (int ey = 0; ey < h; ey += 19) {
          if (!edgeback::rightEdgeBack(sx, sy, ex, ey, w)) continue;
          ++backs;
          arcmenu::Hand hand;
          EXPECT(!arcmenu::recognize(sx, sy, ex, ey, 300, w, h, -1.0f, &hand));
          EXPECT(!freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Left, sx, sy, ex, ey, w, h));
          // Every such swipe is the SDK's right-edge swipe as well (leftward, horizontal-dominant).
          EXPECT(freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Right, sx, sy, ex, ey, w, h));
        }
  EXPECT(backs > 1000);
}

}  // namespace

int main() {
  tapRouting();
  rightEdgeBack(480, 800);
  rightEdgeBack(684, 1216);
  rightEdgeBack(800, 480);  // landscape
  if (failures) {
    std::printf("touch_interrupt: %d failure(s)\n", failures);
    return EXIT_FAILURE;
  }
  std::printf("touch_interrupt: PASS\n");
  return EXIT_SUCCESS;
}
