#pragma once

#include <cassert>
#include <string>

// A selected row is a black fill followed by white text inside it, never an outline.
struct RowPaint {
  int top = -1, bottom = -1;
  std::string selectedLabel;
  void fillRect(int, int y, int, int h, bool black) {
    assert(black && top < 0 && h > 0);
    top = y;
    bottom = y + h;
  }
  void recordText(int y, const char* label, bool black) {
    const bool selected = top <= y && y < bottom;
    assert(black != selected);
    if (selected) selectedLabel = label;
  }
};
