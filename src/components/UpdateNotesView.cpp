#include "UpdateNotesView.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "components/UiDensity.h"
#include "fontIds.h"

namespace {
constexpr int kFontId = UI_10_FONT_ID;
// A single paragraph longer than this many lines is cut with an ellipsis by
// wrappedText(); release notes never come close.
constexpr int kMaxLinesPerParagraph = 48;
}  // namespace

void UpdateNotesView::setText(const std::string& text) {
  text_ = text;
  lines_.clear();
  wrappedWidth_ = -1;
  page_.store(0);
  pages_.store(1);
}

void UpdateNotesView::wrap(const GfxRenderer& renderer, const int width) {
  lines_.clear();
  wrappedWidth_ = width;
  size_t start = 0;
  bool lastBlank = true;  // drops leading blank lines and collapses runs
  while (start <= text_.size()) {
    size_t end = text_.find('\n', start);
    if (end == std::string::npos) end = text_.size();
    std::string para = text_.substr(start, end - start);
    start = end + 1;
    para.erase(std::remove(para.begin(), para.end(), '\r'), para.end());
    // Markdown headings from the release page: keep the text, drop the hashes.
    size_t skip = 0;
    while (skip < para.size() && para[skip] == '#') skip++;
    if (skip > 0 && skip < para.size() && para[skip] == ' ') para.erase(0, skip + 1);
    const bool blank = para.find_first_not_of(" \t") == std::string::npos;
    if (blank) {
      if (!lastBlank) lines_.emplace_back();
      lastBlank = true;
    } else {
      for (auto& line : renderer.wrappedText(kFontId, para.c_str(), width, kMaxLinesPerParagraph)) {
        lines_.push_back(std::move(line));
      }
      lastBlank = false;
    }
    if (end == text_.size()) break;
  }
  while (!lines_.empty() && lines_.back().empty()) lines_.pop_back();
}

void UpdateNotesView::draw(const GfxRenderer& renderer, const Rect& box, const char* placeholder) {
  const int lineHeight = renderer.getLineHeight(kFontId);
  if (text_.empty()) {
    if (placeholder) renderer.drawText(kFontId, box.x, box.y, placeholder);
    return;
  }
  if (wrappedWidth_ != box.width) wrap(renderer, box.width);

  int perPage = std::max(1, box.height / lineHeight);
  int pages = std::max(1, (static_cast<int>(lines_.size()) + perPage - 1) / perPage);
  if (pages > 1) {
    // Reserve the bottom line for the page counter.
    perPage = std::max(1, perPage - 1);
    pages = std::max(1, (static_cast<int>(lines_.size()) + perPage - 1) / perPage);
  }
  pages_.store(pages);
  int page = std::clamp(page_.load(), 0, pages - 1);
  page_.store(page);

  const int first = page * perPage;
  const int last = std::min(first + perPage, static_cast<int>(lines_.size()));
  for (int i = first; i < last; i++) {
    if (lines_[i].empty()) continue;
    renderer.drawText(kFontId, box.x, box.y + (i - first) * lineHeight, lines_[i].c_str());
  }
  if (pages > 1) {
    char counter[16];
    snprintf(counter, sizeof(counter), "%d/%d", page + 1, pages);
    const int w = renderer.getTextWidth(SMALL_FONT_ID, counter);
    renderer.drawText(SMALL_FONT_ID, box.x + box.width - w,
                      box.y + box.height - renderer.getLineHeight(SMALL_FONT_ID), counter);
  }
}

bool UpdateNotesView::nextPage() {
  const int page = page_.load();
  if (page + 1 >= pages_.load()) return false;
  page_.store(page + 1);
  return true;
}

bool UpdateNotesView::previousPage() {
  const int page = page_.load();
  if (page <= 0) return false;
  page_.store(page - 1);
  return true;
}

void UpdateNotesView::drawButton(const GfxRenderer& renderer, const Rect& rect, const char* label,
                                 const bool filled) {
  if (rect.width <= 0 || rect.height <= 0 || !label) return;
  if (filled)
    renderer.fillRoundedRect(rect.x, rect.y, rect.width, rect.height, ui::pick(3, 4), Color::Black);
  else
    renderer.drawRoundedRect(rect.x, rect.y, rect.width, rect.height, ui::pick(1, 2), ui::pick(3, 4), true);
  const std::string text = renderer.truncatedText(UI_10_FONT_ID, label, rect.width - ui::pick(12, 16));
  const int tw = renderer.getTextWidth(UI_10_FONT_ID, text.c_str());
  renderer.drawText(UI_10_FONT_ID, rect.x + (rect.width - tw) / 2,
                    rect.y + (rect.height - renderer.getLineHeight(UI_10_FONT_ID)) / 2, text.c_str(), !filled);
}
