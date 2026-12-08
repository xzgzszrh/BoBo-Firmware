#include "WeReadXhtmlCodec.h"

#include "WeReadPrivateCache.h"

#if defined(ENABLE_CHINESE_VERSION) || defined(CROSSPOINT_EMULATED)

#include <array>
#include <cctype>
#include <cstring>

namespace WeReadXhtmlCodec {
namespace {

constexpr char kSourceOffsetMarkerName[] = "wr-co:";

bool isUtf8Continuation(const uint8_t value) { return (value & 0xC0) == 0x80; }

uint32_t utf16Width(const uint8_t utf8Lead) { return utf8Lead >= 0xF0 && utf8Lead <= 0xF4 ? 2U : 1U; }

enum class SourceOffsetDirection : uint8_t {
  VisibleToNative,
  NativeToVisible,
};

class SourceOffsetResolver {
 public:
  SourceOffsetResolver(const SourceOffsetDirection direction, const uint32_t target)
      : direction_(direction), target_(target) {}

  bool feed(const uint8_t* data, const size_t length) {
    if (!data) return false;
    for (size_t i = 0; i < length && !invalid_; ++i) consume(data[i]);
    return !invalid_;
  }

  bool finish(uint32_t& result) {
    if (invalid_ || state_ != State::Text || !hasMarker_) return false;
    if (!found_) {
      switch (direction_) {
        case SourceOffsetDirection::VisibleToNative:
          if (visibleOffset_ == target_) setResult(nativeOffset_);
          break;
        case SourceOffsetDirection::NativeToVisible:
          if (target_ <= nativeOffset_) setResult(visibleOffset_);
          break;
      }
    }
    if (!found_) return false;
    result = result_;
    return true;
  }

 private:
  enum class State : uint8_t {
    Text,
    Tag,
    Entity,
  };

  void setResult(const uint32_t value) {
    if (found_) return;
    result_ = value;
    found_ = true;
  }

  void consume(const uint8_t value) {
    switch (state_) {
      case State::Text:
        consumeText(value);
        return;
      case State::Tag:
        consumeTag(value);
        return;
      case State::Entity:
        consumeEntity(value);
        return;
    }
  }

  void consumeText(const uint8_t value) {
    if (value == '<') {
      previousWasCarriageReturn_ = false;
      state_ = State::Tag;
      tokenLength_ = 0;
      tokenOverflow_ = false;
      return;
    }
    if (!insideBody_) return;
    if (value == '&') {
      previousWasCarriageReturn_ = false;
      state_ = State::Entity;
      tokenLength_ = 0;
      tokenOverflow_ = false;
      return;
    }
    if (isUtf8Continuation(value)) return;
    if (value == '\n' && previousWasCarriageReturn_) {
      if (hasMarker_) {
        if (direction_ == SourceOffsetDirection::NativeToVisible && target_ <= nativeOffset_) {
          setResult(visibleOffset_);
          return;
        }
        ++nativeOffset_;
      }
      previousWasCarriageReturn_ = false;
      return;
    }
    onVisibleCodepoint(utf16Width(value));
    previousWasCarriageReturn_ = value == '\r';
  }

  void consumeTag(const uint8_t value) {
    if (value == '>') {
      token_[tokenLength_] = '\0';
      processTag();
      state_ = State::Text;
      return;
    }
    if (tokenLength_ + 1 < sizeof(token_)) {
      token_[tokenLength_++] = static_cast<char>(value);
    } else {
      tokenOverflow_ = true;
    }
  }

  void consumeEntity(const uint8_t value) {
    if (value == ';') {
      token_[tokenLength_] = '\0';
      // Entities are bounded by source markers, so only advance the visible
      // coordinate. The following marker supplies the next native offset.
      onVisibleCodepoint(0);
      state_ = State::Text;
      return;
    }
    if (value == '<' || value == '&' || std::isspace(value) || tokenLength_ + 1 >= sizeof(token_)) {
      invalid_ = true;
      return;
    }
    token_[tokenLength_++] = static_cast<char>(value);
  }

  void processTag() {
    static constexpr char kCommentPrefix[] = "!--";
    constexpr size_t kCommentPrefixLength = sizeof(kCommentPrefix) - 1;
    constexpr size_t kMarkerNameLength = sizeof(kSourceOffsetMarkerName) - 1;
    constexpr size_t kMarkerPrefixLength = kCommentPrefixLength + kMarkerNameLength;
    if (!tokenOverflow_ && strncmp(token_, kCommentPrefix, kCommentPrefixLength) == 0 &&
        strncmp(token_ + kCommentPrefixLength, kSourceOffsetMarkerName, kMarkerNameLength) == 0) {
      processMarker(kMarkerPrefixLength);
      return;
    }

    if (strcmp(token_, "body") == 0) insideBody_ = true;
    if (strcmp(token_, "/body") == 0) insideBody_ = false;
  }

  void processMarker(const size_t prefixLength) {
    if (!insideBody_ || tokenLength_ <= prefixLength + 2 || token_[tokenLength_ - 2] != '-' ||
        token_[tokenLength_ - 1] != '-') {
      invalid_ = true;
      return;
    }
    uint32_t value = 0;
    for (size_t i = prefixLength; i + 2 < tokenLength_; ++i) {
      if (token_[i] < '0' || token_[i] > '9') {
        invalid_ = true;
        return;
      }
      const uint32_t digit = static_cast<uint32_t>(token_[i] - '0');
      if (value > (UINT32_MAX - digit) / 10) {
        invalid_ = true;
        return;
      }
      value = value * 10 + digit;
    }
    if (hasMarker_ && value < lastMarkerOffset_) {
      invalid_ = true;
      return;
    }
    nativeOffset_ = value;
    lastMarkerOffset_ = value;
    hasMarker_ = true;
    if (direction_ == SourceOffsetDirection::NativeToVisible && target_ <= value) setResult(visibleOffset_);
  }

  void onVisibleCodepoint(const uint32_t width) {
    if (hasMarker_) {
      switch (direction_) {
        case SourceOffsetDirection::VisibleToNative:
          if (visibleOffset_ == target_) {
            setResult(nativeOffset_);
            return;
          }
          break;
        case SourceOffsetDirection::NativeToVisible:
          if (target_ <= nativeOffset_ || target_ < nativeOffset_ + width) {
            setResult(visibleOffset_);
            return;
          }
          break;
      }
      nativeOffset_ += width;
    }
    ++visibleOffset_;
  }

  SourceOffsetDirection direction_;
  uint32_t target_ = 0;
  uint32_t visibleOffset_ = 0;
  uint32_t nativeOffset_ = 0;
  uint32_t lastMarkerOffset_ = 0;
  uint32_t result_ = 0;
  State state_ = State::Text;
  char token_[40] = {};
  size_t tokenLength_ = 0;
  bool insideBody_ = false;
  bool tokenOverflow_ = false;
  bool hasMarker_ = false;
  bool found_ = false;
  bool invalid_ = false;
  bool previousWasCarriageReturn_ = false;
};

bool resolveSourceOffset(const std::string& path, const SourceOffsetDirection direction, const uint32_t input,
                         uint32_t& output) {
  WeReadPrivateCache::Reader file;
  if (!file.open(path)) return false;
  SourceOffsetResolver resolver(direction, input);
  std::array<uint8_t, 128> buffer{};
  while (file.available()) {
    const int count = file.read(buffer.data(), buffer.size());
    if (count <= 0 || !resolver.feed(buffer.data(), static_cast<size_t>(count))) return false;
  }
  return resolver.finish(output);
}

}  // namespace

bool writeLiteral(Print& output, const char* text) {
  return output.write(reinterpret_cast<const uint8_t*>(text), strlen(text)) == strlen(text);
}

bool writeXmlText(Print& output, const char* text) {
  if (!text) return true;
  for (const auto* p = reinterpret_cast<const uint8_t*>(text); *p; ++p) {
    const char* escaped = nullptr;
    switch (*p) {
      case '&':
        escaped = "&amp;";
        break;
      case '<':
        escaped = "&lt;";
        break;
      case '>':
        escaped = "&gt;";
        break;
      case '"':
        escaped = "&quot;";
        break;
      case '\'':
        escaped = "&apos;";
        break;
      default:
        if (output.write(*p) != 1) return false;
        continue;
    }
    if (output.write(reinterpret_cast<const uint8_t*>(escaped), strlen(escaped)) != strlen(escaped)) return false;
  }
  return true;
}

bool nativeToVisibleOffset(const std::string& path, const uint32_t nativeOffset, uint32_t& visibleOffset) {
  return resolveSourceOffset(path, SourceOffsetDirection::NativeToVisible, nativeOffset, visibleOffset);
}

}  // namespace WeReadXhtmlCodec

#endif
