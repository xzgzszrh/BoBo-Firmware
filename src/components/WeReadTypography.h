#pragma once
#include <GfxRenderer.h>

#include <string_view>
#include <vector>
inline std::vector<std::string> wrapReadingText(const GfxRenderer& renderer, int font, std::string_view text, int width,
                                                int maxLines, EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  std::vector<std::string> lines;
  lines.reserve(maxLines);
  size_t start = 0;
  while (start < text.size() && static_cast<int>(lines.size()) < maxLines) {
    size_t end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    std::string paragraph(text.substr(start, end - start));
    for (char& c : paragraph)
      if (c == '\r' || c == '\t') c = ' ';
    if (paragraph.empty())
      lines.emplace_back();
    else {
      auto wrapped = renderer.wrappedText(font, paragraph.c_str(), width, maxLines - lines.size(), style);
      for (auto& line : wrapped) lines.push_back(std::move(line));
    }
    start = end + 1;
  }
  return lines;
}
