#pragma once
#include <ArduinoJson.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace WeReadCommunity {
// Own imports (CB_) and official-account articles (MP_) have no public
// highlights or reviews; the gateway answers them with an empty body.
inline bool sharedCommunity(std::string_view id) { return !id.starts_with("CB_") && !id.starts_with("MP_"); }
constexpr size_t MAX_HIGHLIGHTS = 20;
constexpr size_t MAX_THOUGHTS = 6;
constexpr size_t MAX_CHAPTER_HIGHLIGHTS = 256;
// Chapter key under which the account's own highlights are stored and shown.
constexpr uint32_t kMyNotes = UINT32_MAX;
struct Highlight {
  uint32_t chapterUid = 0, start = 0, end = 0, readers = 0;
  std::string text;
  std::string chapter;
  std::string range;
};
struct HighlightPage {
  std::vector<Highlight> items;
  uint32_t total = 0;
  bool chapterRanges = false;
  std::string etag;  // BoBo Cloud's tag of a chapter's underlines: a match comes back unchanged (304)
};
struct Thought {
  std::string author, text;
  uint32_t createdAt = 0;
};
struct ThoughtPage {
  std::vector<Thought> items;
  uint32_t total = 0, next = 0;
  uint64_t syncKey = 0;
  bool hasMore = false;
};
enum class Download : uint8_t { TextOnly, Highlights, HighlightsAndThoughts };
inline bool validBookId(std::string_view id) {
  if (id.empty() || id.size() > 63) return false;
  for (unsigned char c : id)
    if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') && c != '-' && c != '_')
      return false;
  return true;
}
inline bool parseRange(std::string_view range, uint32_t& start, uint32_t& end) {
  const size_t dash = range.find('-');
  if (dash == std::string_view::npos || dash == 0 || dash + 1 == range.size()) return false;
  auto number = [](std::string_view s, uint32_t& value) {
    value = 0;
    for (char c : s) {
      if (c < '0' || c > '9' || value > (UINT32_MAX - static_cast<unsigned>(c - '0')) / 10) return false;
      value = value * 10 + static_cast<unsigned>(c - '0');
    }
    return true;
  };
  return number(range.substr(0, dash), start) && number(range.substr(dash + 1), end) && end > start;
}
inline std::string boundedText(const char* text, size_t limit) {
  if (!text) return {};
  std::string_view view(text);
  size_t end = std::min(limit, view.size());
  while (end < view.size() && end > 0 && (static_cast<uint8_t>(view[end]) & 0xc0) == 0x80) --end;
  return std::string(view.substr(0, end));
}
inline bool parseHighlights(JsonVariantConst root, HighlightPage& out) {
  if ((root["errcode"] | (root["errCode"] | 0)) != 0) return false;
  out.items.clear();
  // A book without popular highlights comes back as just {"synckey":0}.
  if (!root["items"].is<JsonArrayConst>()) {
    out.chapterRanges = root["chapterRanges"] | false;
    out.total = 0;
    return root.is<JsonObjectConst>();
  }
  out.chapterRanges = root["chapterRanges"] | false;
  const size_t limit = out.chapterRanges ? MAX_CHAPTER_HIGHLIGHTS : MAX_HIGHLIGHTS;
  out.items.reserve(std::min(root["items"].size(), limit));
  out.total = root["totalCount"] | 0U;
  for (JsonObjectConst item : root["items"].as<JsonArrayConst>()) {
    if (out.items.size() >= limit) break;
    Highlight h;
    h.range = item["range"] | "";
    if (!parseRange(h.range, h.start, h.end)) continue;
    h.chapterUid = item["chapterUid"] | 0U;
    h.readers = item["totalCount"] | 0U;
    h.text = boundedText(item["markText"] | "", 2048);
    if (h.text.empty() && !out.chapterRanges) continue;
    for (JsonObjectConst chapter : root["chapters"].as<JsonArrayConst>()) {
      if ((chapter["chapterUid"] | UINT32_MAX) == h.chapterUid) {
        h.chapter = boundedText(chapter["title"] | "", 192);
        break;
      }
    }
    out.items.push_back(std::move(h));
  }
  return true;
}
inline bool parseThoughts(JsonVariantConst root, std::string_view range, uint32_t current, ThoughtPage& out) {
  if (!root["reviews"].is<JsonArrayConst>() || (root["errcode"] | (root["errCode"] | 0)) != 0) return false;
  for (JsonObjectConst group : root["reviews"].as<JsonArrayConst>()) {
    if (std::string_view(group["range"] | "") != range) continue;
    out.items.clear();
    out.items.reserve(MAX_THOUGHTS);
    out.total = group["totalCount"] | 0U;
    out.next = group["maxIdx"] | 0U;
    out.syncKey = group["synckey"] | uint64_t(0);
    out.hasMore = (group["hasMore"] | 0) != 0 && out.next > current;
    for (JsonObjectConst row : group["pageReviews"].as<JsonArrayConst>()) {
      if (out.items.size() >= MAX_THOUGHTS) break;
      auto review = row["review"];
      Thought t;
      t.author = boundedText(review["author"]["name"] | (review["author"]["nickName"] | ""), 96);
      t.text = boundedText(review["content"] | "", 4096);
      t.createdAt = review["createTime"] | 0U;
      if (!t.text.empty()) out.items.push_back(std::move(t));
    }
    return true;
  }
  return false;
}
// Match quotes across line wrapping without guessing native HTML/UTF-16 offsets.
inline std::string normalized(std::string_view text) {
  std::string result;
  result.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    const unsigned char c = text[i];
    if (c <= 0x20) {
      ++i;
      continue;
    }
    if (i + 1 < text.size() && c == 0xc2 &&
        (static_cast<uint8_t>(text[i + 1]) == 0xa0 || static_cast<uint8_t>(text[i + 1]) == 0xad)) {
      i += 2;
      continue;
    }
    if (i + 2 < text.size() && c == 0xe3 && static_cast<unsigned char>(text[i + 1]) == 0x80 &&
        static_cast<unsigned char>(text[i + 2]) == 0x80) {
      i += 3;
      continue;
    }
    result += text[i++];
  }
  return result;
}
struct Match {
  size_t begin = 0, end = 0;
  explicit operator bool() const { return end > begin; }
};
inline Match matchQuote(std::string_view page, std::string_view quote) {
  if (quote.empty()) return {};
  auto found = page.find(quote);
  if (found != std::string_view::npos) {
    if (page.find(quote, found + 1) != std::string_view::npos) return {};  // ambiguous repeated quote
    return {found, found + quote.size()};
  }
  constexpr size_t MIN_FRAGMENT_BYTES = 36;
  if (page.size() >= MIN_FRAGMENT_BYTES && quote.find(page) != std::string_view::npos) return {0, page.size()};
  for (size_t n = std::min(page.size(), quote.size()); n >= MIN_FRAGMENT_BYTES; --n) {
    if ((static_cast<uint8_t>(quote[quote.size() - n]) & 0xc0) != 0x80 &&
        page.substr(0, n) == quote.substr(quote.size() - n))
      return {0, n};
    if ((static_cast<uint8_t>(page[page.size() - n]) & 0xc0) != 0x80 &&
        page.substr(page.size() - n) == quote.substr(0, n))
      return {page.size() - n, page.size()};
  }
  return {};
}
}  // namespace WeReadCommunity
