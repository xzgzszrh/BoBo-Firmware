#pragma once
#include <StreamingJsonParser.h>

#include <cctype>
#include <cstring>
namespace WeReadProtocol {
class ReaderStateParser {
 public:
  char ps[128] = {}, pc[128] = {}, token[128] = {};
  explicit ReaderStateParser(const char* book)
      : book_(book),
        parser_({this, key, value, value, nullptr, nullptr, objectStart, objectEnd, arrayStart, arrayEnd, nullptr}) {}
  bool complete() const { return readerDone_ && bookMatches_ && ps[0] && !parser_.hasError(); }
  bool ready() const { return bookMatches_ && ps[0] && hasPc_ && !parser_.hasError(); }
  bool feed(const uint8_t* bytes, size_t size) {
    static constexpr char marker[] = "window.__INITIAL_STATE__";
    for (size_t i = 0; i < size && !readerDone_ && !parser_.hasError(); ++i) {
      const char c = bytes[i];
      if (stage_ == 0) {
        if (c == marker[matched_])
          ++matched_;
        else
          matched_ = c == marker[0] ? 1 : 0;
        if (matched_ == sizeof(marker) - 1) stage_ = 1;
      } else if (stage_ == 1) {
        if (c == '=')
          stage_ = 2;
        else if (!std::isspace(static_cast<unsigned char>(c))) {
          stage_ = 0;
          matched_ = 0;
        }
      } else if (stage_ == 2) {
        if (c == '{') {
          stage_ = 3;
          parser_.feed(&c, 1);
        } else if (!std::isspace(static_cast<unsigned char>(c))) {
          stage_ = 0;
          matched_ = 0;
        }
      } else
        parser_.feed(&c, 1);
    }
    return !parser_.hasError();
  }

 private:
  enum class Field { None, Reader, BookInfo, BookId, Ps, Pc, Token };
  const char* book_;
  StreamingJsonParser parser_;
  unsigned depth_ = 0, readerDepth_ = 0, infoDepth_ = 0, stage_ = 0, matched_ = 0;
  bool readerDone_ = false, bookMatches_ = false, hasPc_ = false;
  Field field_ = Field::None;
  static void key(void* raw, const char* key, size_t) {
    auto& p = *static_cast<ReaderStateParser*>(raw);
    p.field_ = Field::None;
    if (p.depth_ == 1 && !strcmp(key, "reader"))
      p.field_ = Field::Reader;
    else if (p.readerDepth_ && p.depth_ == p.readerDepth_) {
      if (!strcmp(key, "bookInfo"))
        p.field_ = Field::BookInfo;
      else if (!strcmp(key, "psvts"))
        p.field_ = Field::Ps;
      else if (!strcmp(key, "pclts"))
        p.field_ = Field::Pc;
      else if (!strcmp(key, "token"))
        p.field_ = Field::Token;
    } else if (p.infoDepth_ && p.depth_ == p.infoDepth_ && !strcmp(key, "bookId"))
      p.field_ = Field::BookId;
  }
  static void value(void* raw, const char* text, size_t size) {
    auto& p = *static_cast<ReaderStateParser*>(raw);
    if (p.field_ == Field::Pc) p.hasPc_ = true;
    char* out = p.field_ == Field::Ps      ? p.ps
                : p.field_ == Field::Pc    ? p.pc
                : p.field_ == Field::Token ? p.token
                                           : nullptr;
    if (out && size < 128) {
      memcpy(out, text, size);
      out[size] = 0;
    }
    if (p.field_ == Field::BookId) p.bookMatches_ = strlen(p.book_) == size && !memcmp(p.book_, text, size);
    p.field_ = Field::None;
  }
  static void objectStart(void* raw) {
    auto& p = *static_cast<ReaderStateParser*>(raw);
    ++p.depth_;
    if (p.field_ == Field::Reader) p.readerDepth_ = p.depth_;
    if (p.field_ == Field::BookInfo) p.infoDepth_ = p.depth_;
    p.field_ = Field::None;
  }
  static void objectEnd(void* raw) {
    auto& p = *static_cast<ReaderStateParser*>(raw);
    if (p.readerDepth_ && p.depth_ == p.readerDepth_) p.readerDone_ = true;
    if (p.depth_ == p.infoDepth_) p.infoDepth_ = 0;
    if (p.depth_) --p.depth_;
    p.field_ = Field::None;
  }
  static void arrayStart(void* raw) {
    auto& p = *static_cast<ReaderStateParser*>(raw);
    ++p.depth_;
    p.field_ = Field::None;
  }
  static void arrayEnd(void* raw) {
    auto& p = *static_cast<ReaderStateParser*>(raw);
    if (p.depth_) --p.depth_;
    p.field_ = Field::None;
  }
};
}  // namespace WeReadProtocol
