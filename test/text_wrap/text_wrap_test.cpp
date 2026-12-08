// GfxRenderer::wrappedText's line breaking (lib/GfxRenderer/TextWrap.h) against FreeInkUI's
// layoutText (freeink-sdk FreeInkUICore.h), which measures the list rows wrappedText then draws
// (BoBoOS 2.6: list subtitles broke right after a Latin word such as "BoBo"). Both are
// compiled unchanged; run by test/text_wrap/run_tests.py, which passes every UI string of
// lib/I18n/translations/*.yaml as the corpus.
#include <FreeInkUICore.h>
#include <TextWrap.h>
#include <Utf8.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace {
int failures = 0;
#define CHECK(cond)                                                               \
  do {                                                                            \
    if (!(cond)) {                                                                \
      std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
      ++failures;                                                                 \
    }                                                                             \
  } while (0)

using freeink::ui::BitmapRef;
using freeink::ui::Color;
using freeink::ui::FontId;
using freeink::ui::Paint;
using freeink::ui::Point;
using freeink::ui::Rect;
using freeink::ui::Size;
using freeink::ui::TextStyle;

// Width models: `bytes` = 6 px per UTF-8 byte (the SDK's own host tests); `glyphs` = per
// code point, CJK 20 px, space 5 px, other characters 8-12 px (uneven, like a real font).
int cpWidth(const uint32_t cp, const bool bytes) {
  if (bytes) return cp < 0x80 ? 6 : cp < 0x800 ? 12 : cp < 0x10000 ? 18 : 24;
  if (cp == ' ') return 5;
  if (cp >= 0x2E80) return 20;
  return 8 + static_cast<int>(cp % 5);
}
int width(const char* text, const size_t len, const bool bytes) {
  int w = 0;
  const auto* p = reinterpret_cast<const unsigned char*>(text);
  const auto* end = p + len;
  while (p < end && *p) w += cpWidth(utf8NextCodepoint(&p), bytes);
  return w;
}

class Target final : public freeink::ui::DrawTarget {
 public:
  explicit Target(const bool bytes) : bytes_(bytes) {}
  Size measureText(FontId, const char* text, TextStyle) const override {
    return Size{static_cast<int16_t>(width(text, std::strlen(text), bytes_)), 12};
  }
  int16_t lineHeight(FontId) const override { return 12; }
  void fill(Rect, Paint, uint8_t, uint8_t) override {}
  void stroke(Rect, Paint, uint8_t, uint8_t, uint8_t) override {}
  void line(Point, Point, uint8_t, Paint) override {}
  void triangle(Point, Point, Point, Paint) override {}
  void text(Rect, const char*, TextStyle) override {}
  void bitmap(Rect, BitmapRef, freeink::ui::BitmapMode, Paint, freeink::ui::Rotation) override {}

 private:
  bool bytes_;
};

std::vector<std::string> sdkLines(const std::string& s, const int w, const int maxLines, const bool bytes) {
  Target target(bytes);
  TextStyle style;
  style.maxLines = static_cast<uint8_t>(maxLines);
  std::vector<std::string> out;
  freeink::ui::layoutText(target, Rect{0, 0, static_cast<int16_t>(w), 1000}, s.c_str(), style,
                          [&](const char* line, Rect) { out.emplace_back(line); });
  return out;
}

std::vector<std::string> fwLines(const std::string& s, const int w, const int maxLines, const bool bytes) {
  return textwrap::wrap(
      s, w, maxLines, [&](const std::string& line) { return width(line.data(), line.size(), bytes); },
      [](const std::string& rest) { return rest; });
}

bool same(const std::vector<std::string>& a, const std::vector<std::string>& b) { return a == b; }

void vectors() {
  // The Xiaozhi note: line 1 used to end right after "BoBo".
  const std::string note = "小智模式下不使用 BoBo 的对话记忆和阅读习惯；小智的记忆由小智服务管理。";
  const std::vector<std::string> expect = {"小智模式下不使用 BoBo 的对", "话记忆和阅读习惯；小智的", "记忆由小智服务管理。"};
  CHECK(fwLines(note, 220, 4, true) == expect);
  CHECK(sdkLines(note, 220, 4, true) == expect);
  CHECK((fwLines("一二三四五，六", 90, 4, true) == std::vector<std::string>{"一二三四", "五，六"}));
  CHECK((fwLines("一二三（四）", 72, 4, true) == std::vector<std::string>{"一二三", "（四）"}));
  CHECK((fwLines("中文English中文", 54, 4, true) == std::vector<std::string>{"中文", "English", "中文"}));
  CHECK((fwLines("abcdefg中", 30, 4, true) == std::vector<std::string>{"abcde", "fg中"}));
  CHECK((fwLines("hello world again", 72, 4, true) == std::vector<std::string>{"hello world", "again"}));
  // Hangul stays whole (space-delimited).
  CHECK((fwLines("한국어 문장", 60, 4, true) == std::vector<std::string>{"한국어", "문장"}));
  // The last line takes the rest of the text.
  CHECK((fwLines("一二三四五六七", 54, 2, true) == std::vector<std::string>{"一二三", "四五六七"}));
  CHECK(fwLines("", 100, 3, true).empty());
  CHECK(fwLines("   ", 100, 3, true).empty());
}

// Every UI string, at a spread of widths, under both width models: the same lines, and the
// same line count when the line budget runs out.
void corpus(const char* path) {
  std::ifstream in(path);
  std::string s;
  int strings = 0, compared = 0;
  while (std::getline(in, s)) {
    if (s.empty()) continue;
    ++strings;
    for (const bool bytes : {true, false}) {
      for (int w = 40; w <= 640; w += 23) {
        const auto a = sdkLines(s, w, 16, bytes);
        const auto b = fwLines(s, w, 16, bytes);
        ++compared;
        if (a.size() < 16 && !same(a, b)) {
          std::fprintf(stderr, "mismatch w=%d bytes=%d: %s\n", w, bytes, s.c_str());
          for (const auto& l : a) std::fprintf(stderr, "  sdk [%s]\n", l.c_str());
          for (const auto& l : b) std::fprintf(stderr, "  fw  [%s]\n", l.c_str());
          ++failures;
          return;
        }
        CHECK(sdkLines(s, w, 3, bytes).size() == fwLines(s, w, 3, bytes).size());
      }
    }
  }
  std::printf("corpus: %d strings, %d layouts compared\n", strings, compared);
  CHECK(strings > 1000);
}
}  // namespace

int main(int argc, char** argv) {
  vectors();
  if (argc > 1) corpus(argv[1]);
  if (failures) {
    std::fprintf(stderr, "text_wrap: %d failure(s)\n", failures);
    return 1;
  }
  std::printf("text_wrap: PASS\n");
  return 0;
}
