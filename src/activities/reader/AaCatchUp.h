#pragma once
#include <cstdint>

// Main-loop state: the text anti-aliasing a page still owes after a quick turn showed it black and white. Due
// once, kSettleMs after the later of the page's show and the last turn. Times are millis(), wrap-safe.
class AaCatchUp {
 public:
  static constexpr uint32_t kSettleMs = 700;

  // A page shown without its grays owes them when AA is on, the page can take them (text only, a panel with
  // grays) and they were skipped for speed (quick turn, slow-turn hint) or memory. Images are excluded: the
  // S3 overlay waveform darkens what is already on the glass.
  static constexpr bool owed(bool textAa, bool fastTurn, bool slowHint, bool skippedForMemory, bool pageHasImages,
                             bool grayscaleSupported) {
    return textAa && (fastTurn || slowHint || skippedForMemory) && !pageHasImages && grayscaleSupported;
  }

  // A render left a page on screen at shownAt (its completion); owed: the page still lacks its grays.
  void pageShown(uint32_t shownAt, bool owed) {
    owed_ = owed;
    // A turn between the render's end and this report (one loop pass) still counts.
    settleFrom_ = lastInput_ - shownAt < kSettleMs ? lastInput_ : shownAt;
  }
  // A turn or jump: a pending catch-up waits kSettleMs from now.
  void input(uint32_t now) { lastInput_ = settleFrom_ = now; }
  // The reader left the page before its catch-up.
  void clear() { owed_ = false; }
  bool due(uint32_t now) const { return owed_ && now - settleFrom_ >= kSettleMs; }
  // True once per owed page: on the first quiet poll once it is due.
  bool poll(uint32_t now, bool quiet) {
    if (!quiet || !due(now)) return false;
    owed_ = false;
    return true;
  }

 private:
  uint32_t lastInput_ = 0;
  uint32_t settleFrom_ = 0;
  bool owed_ = false;
};
