#pragma once

#include <string>

// Saved reading percentage, or -1 when unavailable. Never builds reading caches.
int loadBookProgress(const std::string& path);

// The saved place in more detail, for BoBo阅读's 首页 and book page.
struct BookPosition {
  int percent = -1;     // as loadBookProgress()
  int chapters = 0;     // table-of-contents entries; 0 = unknown (comics, no cache yet)
  std::string chapter;  // the contents title at the saved place; empty = unknown
};
// Like loadBookProgress(), plus the chapter. Reads the book's existing cache
// only (never builds one); false when there is none.
bool loadBookPosition(const std::string& path, BookPosition& out);
