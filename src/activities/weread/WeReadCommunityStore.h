#pragma once
#include "WeReadCommunityData.h"
namespace WeReadCommunity {
bool populateChapterText(const char* id, uint32_t chapter, HighlightPage& data);
bool loadHighlights(const char* bookId, uint32_t chapter, HighlightPage& out);
bool saveHighlights(const char* bookId, uint32_t chapter, const HighlightPage& data);
bool loadThoughts(const char* bookId, const Highlight& highlight, uint32_t page, ThoughtPage& out);
bool saveThoughts(const char* bookId, const Highlight& highlight, uint32_t page, const ThoughtPage& data);
bool highlightsEnabled(const char* bookId);
bool saveHighlightsEnabled(const char* bookId, bool enabled);
Download downloadChoice(const char* bookId);
}  // namespace WeReadCommunity
