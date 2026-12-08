#pragma once

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "WeReadCommunityData.h"

namespace WeReadCommunity {
// Stream chapter XHTML once for all ranges. Native coordinates are UTF-16
// offsets in the source; sanitized chapters carry explicit wr-co markers.
class NativeRangeText {
 public:
  explicit NativeRangeText(HighlightPage& page, uint32_t targetVisible = UINT32_MAX)
      : page_(page), targetVisible_(targetVisible) {}
  bool offset(uint32_t& result) const {
    if (!offsetFound_) return false;
    result = resolvedOffset_;
    return true;
  }
  void feed(const uint8_t* bytes, size_t length) {
    for (size_t i = 0; i < length; ++i) consume(bytes[i]);
  }
  size_t populated() const {
    return std::count_if(page_.items.begin(), page_.items.end(), [](const Highlight& h) { return !h.text.empty(); });
  }

 private:
  void emit(const char* text, size_t length, uint32_t position) {
    if (!body_) return;
    if (!offsetFound_ && visible_ == targetVisible_) {
      resolvedOffset_ = position;
      offsetFound_ = true;
    }
    ++visible_;
    if (used_ + length > 32 * 1024) return;
    for (auto& h : page_.items) {
      if (position < h.start || position >= h.end || h.text.size() + length > 2048) continue;
      h.text.append(text, length);
      used_ += length;
      if (used_ + length > 32 * 1024) break;
    }
  }
  void entity() {
    uint32_t code = 0;
    if (!strcmp(token_.data(), "amp"))
      code = '&';
    else if (!strcmp(token_.data(), "lt"))
      code = '<';
    else if (!strcmp(token_.data(), "gt"))
      code = '>';
    else if (!strcmp(token_.data(), "quot"))
      code = '"';
    else if (!strcmp(token_.data(), "apos"))
      code = '\'';
    else if (!strcmp(token_.data(), "nbsp"))
      code = 160;
    else if (token_[0] == '#') {
      const bool hex = token_[1] == 'x' || token_[1] == 'X';
      code = strtoul(token_.data() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
    }
    char encoded[4];
    size_t n = 0;
    if (code && code < 0x80)
      encoded[n++] = code;
    else if (code < 0x800 && code) {
      encoded[n++] = 0xc0 | (code >> 6);
      encoded[n++] = 0x80 | (code & 63);
    } else if (code < 0x10000 && code && !(code >= 0xd800 && code <= 0xdfff)) {
      encoded[n++] = 0xe0 | (code >> 12);
      encoded[n++] = 0x80 | ((code >> 6) & 63);
      encoded[n++] = 0x80 | (code & 63);
    } else if (code >= 0x10000 && code <= 0x10ffff) {
      encoded[n++] = 0xf0 | (code >> 18);
      encoded[n++] = 0x80 | ((code >> 12) & 63);
      encoded[n++] = 0x80 | ((code >> 6) & 63);
      encoded[n++] = 0x80 | (code & 63);
    }
    if (n) emit(encoded, n, entityAt_);
  }
  void tag() {
    token_[tokenLength_] = 0;
    if (!strncmp(token_.data(), "!--wr-co:", 9)) {
      native_ = strtoul(token_.data() + 9, nullptr, 10);
      marked_ = true;
    } else if (!strncmp(token_.data(), "body", 4) && (token_[4] == 0 || token_[4] == ' '))
      body_ = true;
    else if (!strncmp(token_.data(), "/body", 5))
      body_ = false;
  }
  void consume(uint8_t c) {
    const bool leading = (c & 0xc0) != 0x80;
    const uint32_t position = native_;
    if (!marked_ && leading) native_ += c >= 0xf0 ? 2 : 1;
    if (state_ == State::Tag) {
      if (c == '>') {
        tag();
        state_ = State::Text;
      } else if (tokenLength_ + 1 < token_.size())
        token_[tokenLength_++] = c;
      return;
    }
    if (state_ == State::Entity) {
      if (c == ';') {
        token_[tokenLength_] = 0;
        entity();
        state_ = State::Text;
      } else if (tokenLength_ + 1 < token_.size())
        token_[tokenLength_++] = c;
      return;
    }
    if (c == '<') {
      state_ = State::Tag;
      tokenLength_ = 0;
      return;
    }
    if (c == '&') {
      state_ = State::Entity;
      tokenLength_ = 0;
      entityAt_ = position;
      return;
    }
    if (!body_) return;
    if (leading) {
      pointLength_ = 0;
      pointExpected_ = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
      pointAt_ = position;
      if (marked_) native_ += c >= 0xf0 ? 2 : 1;
    }
    if (pointLength_ < point_.size()) point_[pointLength_++] = c;
    if (pointLength_ == pointExpected_) {
      const bool duplicateNewline = pointLength_ == 1 && point_[0] == '\n' && previousCr_;
      previousCr_ = pointLength_ == 1 && point_[0] == '\r';
      if (!duplicateNewline) emit(point_.data(), pointLength_, pointAt_);
    }
  }
  enum class State { Text, Tag, Entity };
  HighlightPage& page_;
  std::array<char, 96> token_{};
  std::array<char, 4> point_{};
  size_t tokenLength_ = 0, pointLength_ = 0, pointExpected_ = 1, used_ = 0;
  uint32_t native_ = 0, pointAt_ = 0, entityAt_ = 0;
  uint32_t targetVisible_ = UINT32_MAX, visible_ = 0, resolvedOffset_ = 0;
  bool offsetFound_ = false, previousCr_ = false;
  State state_ = State::Text;
  bool body_ = false, marked_ = false;
};
}  // namespace WeReadCommunity
