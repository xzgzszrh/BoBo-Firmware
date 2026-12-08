#pragma once

// Private helpers shared by the ChapterHtmlSlimParser*.cpp translation units.
// Not part of the parser's public API.

#include <expat.h>

#include <cstddef>
#include <cstring>
#include <iterator>

namespace chapterParserDetail {

inline constexpr const char* HEADER_TAGS[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
// pre keeps its line breaks (ChapterHtmlSlimParser::preLineBreak); section / figure / figcaption /
// dl / dt / dd were inline before, so a caption or a definition ran into the text around it.
inline constexpr const char* BLOCK_TAGS[] = {"p",      "li",     "div",        "br", "blockquote", "ul", "ol", "pre",
                                             "section", "figure", "figcaption", "dl", "dt",         "dd"};
inline constexpr const char* IMAGE_TAGS[] = {"img", "image"};

inline bool isWhitespace(const char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t'; }

inline bool matches(const char* tag_name, const char* const* possible_tags, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (strcmp(tag_name, possible_tags[i]) == 0) {
      return true;
    }
  }
  return false;
}

inline const char* getAttribute(const XML_Char** atts, const char* attrName) {
  if (!atts) return nullptr;
  for (int i = 0; atts[i]; i += 2) {
    if (strcmp(atts[i], attrName) == 0) return atts[i + 1];
  }
  return nullptr;
}

inline bool isHeaderOrBlock(const char* name) {
  return matches(name, HEADER_TAGS, std::size(HEADER_TAGS)) || matches(name, BLOCK_TAGS, std::size(BLOCK_TAGS));
}

}  // namespace chapterParserDetail
