#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "components/themes/BaseTheme.h"  // Rect

class GfxRenderer;

// Paged changelog body shared by the system update page and the new-version
// prompt. setText() runs on the loop task under RenderLock; draw() runs on the
// render task and (re)wraps lazily for the box it is given, so measuring stays
// on the task that owns the fonts. Page turns are plain atomics so the loop
// task can step pages without taking the render lock.
class UpdateNotesView {
 public:
  void setText(const std::string& text);
  bool empty() const { return text_.empty(); }

  // Draws the current page into `box` (one line at the bottom is kept for the
  // "n/m" counter when there is more than one page). An empty text draws
  // `placeholder` instead.
  void draw(const GfxRenderer& renderer, const Rect& box, const char* placeholder);

  bool nextPage();
  bool previousPage();
  int page() const { return page_.load(); }
  int pageCount() const { return pages_.load(); }

  // Button chrome shared by both update screens: filled = primary action.
  static void drawButton(const GfxRenderer& renderer, const Rect& rect, const char* label, bool filled);
  static bool contains(const Rect& rect, int x, int y) {
    return x >= rect.x && x < rect.x + rect.width && y >= rect.y && y < rect.y + rect.height;
  }

 private:
  void wrap(const GfxRenderer& renderer, int width);

  std::string text_;
  std::vector<std::string> lines_;
  int wrappedWidth_ = -1;
  std::atomic<int> page_{0};
  std::atomic<int> pages_{1};
};
