#pragma once

#include <HalMemory.h>

#include <cstdint>

#include "activities/Activity.h"
#include "components/ArcMenu.h"

// The thumb-arc quick menu, pushed by ActivityManager on an arc swipe from the holding side
// or Up+Down together. An overlay: it draws over the page's frame, refreshes only that corner (the platform's fast
// UI waveform) and on close puts back the pixels it covered (saved on open in PSRAM, freed on close) and refreshes
// the same box again - the page below is not repainted. What was chosen is run by ActivityManager after the pop
// (AI chat, the capsule); the full refresh puts the page's pixels back with one GC16 of the whole glass and lets
// the page draw itself again (its greys).
class ArcMenuActivity final : public Activity {
 public:
  // under: the page the menu opens over; underPending: that page had a repaint queued (its frame is stale).
  ArcMenuActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, arcmenu::Hand hand, bool byKeys,
                  const Activity* under, bool underPending, uint32_t openedAtMs);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool allowsArcMenu() const override { return false; }
  // The status-bar tap, the top-edge swipe and the AI key stay off while the menu is open.
  bool suppressesGlobalInput() const override { return true; }

  // For ActivityManager, read before the pop: what was chosen (None: closed), and whether the page underneath
  // gets its own pixels back from the menu (else it is repainted).
  arcmenu::Item chosen() const { return chosen_; }
  bool restoresFrame() const;

 private:
  void close(arcmenu::Item item);
  void apply(arcmenu::Action action);
  // The menu without the key-mode highlight; the parts' times in ms (for the open log line).
  void draw(uint32_t* bandMs, uint32_t* glyphMs, uint32_t* petMs) const;
  void drawHighlight() const;
  bool anyKeyDown() const;

  arcmenu::Layout layout_;
  arcmenu::Machine machine_;
  const Activity* const under_;
  const bool underPending_;
  const uint32_t openedAt_;
  HalMemory::PsramBuffer saved_;  // the frame's bytes under layout_.bounds (GfxRenderer::copyRegionToBuffer)
  HalMemory::PsramBuffer menu_;   // key mode: the drawn menu without its highlight (same box), for highlight moves
  size_t savedBytes_ = 0;
  bool underRendered_ = false;  // the frame held the page's last render when the menu first drew
  bool shown_ = false;          // the menu has been on the glass
  bool closing_ = false;        // close() ran: onExit is the menu's own close, not a replace / sleep
  arcmenu::Item chosen_ = arcmenu::Item::None;
  uint32_t closeAt_ = 0;
  int headerBack_[4] = {}, headerAction_[4] = {};  // the page's header tap targets (the push clears them)
};
