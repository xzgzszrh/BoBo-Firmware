#include <Epub/Page.h>
#include <Epub/ReaderRenderSpec.h>
#include <GfxRenderer.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "src/activities/settings/TextSettingsPreview.h"
#include "src/util/ParagraphIndentMigration.h"

#define class struct
#define private public
#include "Epub/parsers/ChapterHtmlSlimParser.h"
#undef private
#undef class

namespace {

class ChapterHtmlSlimParserTest : public ::testing::TestWithParam<const char*> {
 protected:
  std::string filepath = "unused.xhtml";
  GfxRenderer renderer;
  CssParser cssParser{"/tmp"};
  ChapterHtmlSlimParser parser{nullptr,
                               filepath,
                               renderer,
                               0,
                               1.0f,
                               false,
                               0,
                               static_cast<uint16_t>(renderer.getScreenWidth()),
                               static_cast<uint16_t>(renderer.getScreenHeight()),
                               false,
                               {},
                               true,
                               "",
                               "",
                               0,
                               {},
                               nullptr,
                               &cssParser};

  void SetUp() override { parser.currentTextBlock = std::make_unique<ParsedText>(); }
};

TEST_F(ChapterHtmlSlimParserTest, RubySurvivesPartialParagraphExtraction) {
  ParsedText text;
  text.addWord("a", EpdFontFamily::REGULAR);
  text.addWord("b", EpdFontFamily::REGULAR);
  text.addWord("c", EpdFontFamily::REGULAR);
  text.setRubyForWordAt(2, "c");
  size_t lines = 0;
  text.layoutAndExtractLines(
      renderer, 0, 20,
      [&](std::unique_ptr<TextBlock> line, auto) {
        ++lines;
        EXPECT_TRUE(line->getRubyTexts().empty());
      },
      false);
  EXPECT_EQ(lines, 1u);
  const size_t retainedWords = text.size();
  ASSERT_GT(retainedWords, 0u);
  ASSERT_LT(retainedWords, 3u);
  text.layoutAndExtractLines(renderer, 0, 200, [&](std::unique_ptr<TextBlock> line, auto) {
    ++lines;
    ASSERT_EQ(line->getRubyTexts().size(), retainedWords);
    EXPECT_EQ(line->getRubyTexts().back(), "c");
    for (size_t i = 0; i + 1 < retainedWords; ++i) EXPECT_TRUE(line->getRubyTexts()[i].empty());
  });
  EXPECT_EQ(lines, 2u);
}

TEST_F(ChapterHtmlSlimParserTest, UnequalTableCellsAndRubySurvivePageBreaks) {
  parser.viewportWidth = 240;
  parser.viewportHeight = 32;
  parser.tableRowCells.reserve(2);
  std::multiset<std::string> expected;
  for (int column = 0; column < 2; ++column) {
    auto cell = std::make_unique<ParsedText>();
    for (int index = 0; index < (column == 0 ? 30 : 3); ++index) {
      const auto word = std::string(column == 0 ? "left" : "right") + std::to_string(index);
      expected.insert(word);
      cell->addWord(word, EpdFontFamily::REGULAR);
    }
    if (column == 0) cell->setRubyGroupAt(0, 2, "reading");
    parser.tableRowCells.push_back(std::move(cell));
  }
  std::multiset<std::string> actual;
  unsigned pages = 0;
  unsigned rubyLines = 0;
  auto inspect = [&](std::unique_ptr<Page> page, auto, auto, auto) {
    ++pages;
    for (const auto& element : page->elements) {
      if (element->getTag() != TAG_PageLine) continue;
      const auto& line = static_cast<const PageLine&>(*element);
      const auto& block = *line.getBlock();
      ASSERT_TRUE(block.valid());
      EXPECT_LE(element->yPos + 16 + block.getRubyShift(12), parser.viewportHeight);
      rubyLines += block.hasRuby();
      for (uint16_t word = 0; word < block.wordCount(); ++word) actual.insert(block.wordText(word));
    }
  };
  parser.completePageFn = inspect;
  parser.finishTableRow();
  ASSERT_NE(parser.currentPage, nullptr);
  inspect(std::move(parser.currentPage), 0, 0, 0);
  EXPECT_GT(pages, 2u);
  EXPECT_EQ(rubyLines, 1u);
  EXPECT_EQ(actual, expected);
  for (const auto& lines : parser.tableCellLines) EXPECT_TRUE(lines.empty());
}

TEST_F(ChapterHtmlSlimParserTest, PageImageDeserializeRejectsMissingImageBlock) {
  const auto path = std::filesystem::temp_directory_path() / "crosspoint-missing-image-cache.bin";
  {
    HalFile output;
    ASSERT_TRUE(output.open(path.c_str(), "wb"));
    const int16_t coordinates[] = {0, 0};
    output.write(coordinates, sizeof(coordinates));
  }
  HalFile input;
  ASSERT_TRUE(input.open(path.c_str(), "rb"));
  EXPECT_EQ(PageImage::deserialize(input), nullptr);
}

TEST_P(ChapterHtmlSlimParserTest, KeepsCssVerticalAlignAndInternalLinkMetadata) {
  const char* verticalAlign = GetParam();
  const char* expectedHref = "#note-target";
  const XML_Char* attributes[] = {"href", expectedHref, "style", verticalAlign, nullptr};

  ChapterHtmlSlimParser::startElement(&parser, "a", attributes);
  const uint8_t linkId = parser.currentFootnoteLinkId;
  ASSERT_NE(linkId, 0u);
  ChapterHtmlSlimParser::characterData(&parser, "1", 1);
  ChapterHtmlSlimParser::endElement(&parser, "a");

  ASSERT_EQ(parser.currentTextBlock->size(), 1u);
  const auto style = parser.currentTextBlock->getWordStyleAt(0);
  const auto expectedStyle =
      std::string(verticalAlign).find("super") != std::string::npos ? EpdFontFamily::SUP : EpdFontFamily::SUB;
  EXPECT_NE(static_cast<uint8_t>(style) & static_cast<uint8_t>(expectedStyle), 0u);

  ASSERT_EQ(parser.pendingFootnotes.size(), 1u);
  const FootnoteEntry& footnote = parser.pendingFootnotes.front().second;
  EXPECT_STREQ(footnote.href, expectedHref);
  ASSERT_EQ(parser.currentTextBlock->wordLinkIds.size(), 1u);
  EXPECT_EQ(parser.currentTextBlock->wordLinkIds.front(), linkId);
  EXPECT_TRUE(parser.currentTextBlock->linkTargetMatches(linkId, expectedHref));
}

INSTANTIATE_TEST_SUITE_P(CssVerticalAlign, ChapterHtmlSlimParserTest,
                         ::testing::Values("vertical-align: super", "vertical-align: sub"));

TEST_F(ChapterHtmlSlimParserTest, ParagraphWithHiddenAttributeShouldBeSkipped) {
  const XML_Char* attributes[] = {"hidden", "hidden", nullptr};

  parser.beginParse();
  ChapterHtmlSlimParser::startElement(&parser, "p", attributes);
  ChapterHtmlSlimParser::characterData(&parser, "[HIDDEN]", 8);

  ASSERT_EQ(parser.partWordBufferIndex, 0);
}

TEST_F(ChapterHtmlSlimParserTest, HeaderWithHiddenAttributeShouldBeSkipped) {
  const XML_Char* attributes[] = {"hidden", "hidden", nullptr};

  parser.beginParse();
  ChapterHtmlSlimParser::startElement(&parser, "h1", attributes);
  ChapterHtmlSlimParser::characterData(&parser, "[HIDDEN]", 8);

  ASSERT_EQ(parser.partWordBufferIndex, 0);
}

TEST_F(ChapterHtmlSlimParserTest, SpanWithHiddenAttributeShouldBeSkipped) {
  const XML_Char* attributes[] = {"hidden", "hidden", nullptr};

  parser.beginParse();
  ChapterHtmlSlimParser::startElement(&parser, "p", nullptr);
  ChapterHtmlSlimParser::characterData(&parser, "Before ", 7);
  ChapterHtmlSlimParser::startElement(&parser, "span", attributes);
  ChapterHtmlSlimParser::characterData(&parser, "[HIDDEN]", 8);
  ChapterHtmlSlimParser::endElement(&parser, "span");
  ChapterHtmlSlimParser::characterData(&parser, " After ", 7);

  ASSERT_EQ(parser.currentTextBlock->size(), 2);
  ASSERT_EQ(parser.currentTextBlock->wordAt(0), "Before");
  ASSERT_EQ(parser.currentTextBlock->wordAt(1), "After");
}

TEST_F(ChapterHtmlSlimParserTest, DivWithHiddenAttributeContentShouldBeSkipped) {
  const XML_Char* attributes[] = {"hidden", "hidden", nullptr};

  parser.beginParse();
  ChapterHtmlSlimParser::startElement(&parser, "div", attributes);
  ChapterHtmlSlimParser::startElement(&parser, "p", nullptr);
  ChapterHtmlSlimParser::characterData(&parser, "[HIDDEN]", 8);

  ASSERT_EQ(parser.partWordBufferIndex, 0);
}

TEST_F(ChapterHtmlSlimParserTest, PassesIndentSettingsToNewTextBlock) {
  for (uint8_t spacingLevel : {0, 4}) {
    parser.paragraphSpacing = spacingLevel;
    parser.currentTextBlock.reset();
    parser.setParagraphIndentSpaces(5);
    parser.startNewTextBlock(BlockStyle());
    ASSERT_NE(parser.currentTextBlock, nullptr);
    EXPECT_EQ(parser.currentTextBlock->paragraphIndentSpaces, 5);
  }
}

}  // namespace

// Fixture font: every glyph (U+3000 included) is 8 px, a space 4 px, so one 首行缩进 step is 8 px.
constexpr int kCell = 8;

// 首行缩进 is the reader's: the book's text-indent counts only when it is negative (hanging).
TEST(ParagraphIndentation, UserSettingWinsOverNonnegativeCssAndKeepsHangingIndent) {
  GfxRenderer renderer;
  for (int cssIndent : {-6, 0, 13, 24}) {
    for (uint8_t spaces : {0, 1, 2, 5}) {
      BlockStyle style;
      style.alignment = CssTextAlign::Left;
      style.textIndentDefined = true;
      style.textIndent = cssIndent;
      ParsedText text(false, style, spaces);
      text.addWord("word", EpdFontFamily::REGULAR);
      bool sawLine = false;
      text.layoutAndExtractLines(renderer, 0, 200, [&](std::unique_ptr<TextBlock> line, auto) {
        sawLine = true;
        EXPECT_EQ(line->wordXpos(0), cssIndent < 0 ? cssIndent : kCell * spaces) << cssIndent << " " << int(spaces);
      });
      EXPECT_TRUE(sawLine);
    }
  }
  for (uint8_t spaces : {0, 2}) {
    BlockStyle style;
    style.alignment = CssTextAlign::Left;
    ParsedText text(false, style, spaces);
    text.addWord("word", EpdFontFamily::REGULAR);
    text.layoutAndExtractLines(
        renderer, 0, 200, [&](std::unique_ptr<TextBlock> line, auto) { EXPECT_EQ(line->wordXpos(0), kCell * spaces); });
  }
}

// The step is one full-width cell: word spacing does not change it, CJK tracking does (so the first
// character stays on the cell grid), and the old Latin-space width is gone.
TEST(ParagraphIndentation, StepIsOneFullWidthCellPlusTracking) {
  GfxRenderer renderer;
  EXPECT_EQ(ParsedText::paragraphIndentUnit(renderer, 0), kCell);
  EXPECT_EQ(ParsedText::paragraphIndentUnit(renderer, 0, 2), kCell + 2);
  EXPECT_EQ(ParsedText::paragraphIndentUnit(renderer, 0, -20), 0);
  for (const auto& [tracking, wordPercent, expected] :
       std::vector<std::tuple<int8_t, uint8_t, int>>{{0, 75, 16}, {0, 200, 16}, {2, 100, 20}, {-1, 100, 14}}) {
    BlockStyle style;
    style.alignment = CssTextAlign::Left;
    ParsedText text(false, style, 2);
    text.addWord("word", EpdFontFamily::REGULAR);
    text.layoutAndExtractLines(
        renderer, 0, 200, [&](std::unique_ptr<TextBlock> line, auto) { EXPECT_EQ(line->wordXpos(0), expected); },
        true, tracking, wordPercent);
  }
}

TEST(ParagraphIndentation, PreservesAlignmentEligibility) {
  GfxRenderer renderer;
  for (const auto alignment : {CssTextAlign::Left, CssTextAlign::Center}) {
    for (uint8_t spaces : {0, 2}) {
      BlockStyle style;
      style.alignment = alignment;
      style.textIndentDefined = true;
      style.textIndent = 0;
      ParsedText text(false, style, spaces);
      text.addWord("word", EpdFontFamily::REGULAR);
      text.layoutAndExtractLines(renderer, 0, 200, [&](std::unique_ptr<TextBlock> line, auto) {
        if (alignment == CssTextAlign::Left)
          EXPECT_EQ(line->wordXpos(0), kCell * spaces);
        else
          EXPECT_EQ(line->wordXpos(0), 84);
      });
    }
  }
}

TEST(ParagraphIndentation, ReducesOnlyFirstLineAvailableWidth) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Left;
  for (uint8_t spaces : {1, 2, 5}) {
    ParsedText text(false, style, spaces);
    text.addWord("ab", EpdFontFamily::REGULAR);
    text.addWord("cd", EpdFontFamily::REGULAR);
    unsigned lines = 0;
    // 8 px indent + 16 + 4 + 16 fills 44 px exactly; a wider indent wraps "cd".
    text.layoutAndExtractLines(renderer, 0, 44, [&](std::unique_ptr<TextBlock>, auto) { ++lines; });
    EXPECT_EQ(lines, spaces == 1 ? 1u : 2u);
  }
}

TEST(ParagraphIndentation, PreviewKeyTracksOffAndWidths) {
  textsettings::PreviewKey off;
  EXPECT_EQ(off.paragraphIndentSpaces, 2);
  off.paragraphIndentSpaces = 0;
  auto on = off;
  on.paragraphIndentSpaces = 5;
  EXPECT_NE(off, on);
  on.paragraphIndentSpaces = 2;
  EXPECT_NE(off, on);
}

TEST(ParagraphIndentation, MigratesLegacySettingsAndClampsWidths) {
  EXPECT_EQ(migrateParagraphIndentSpaces(false, 0, true), 0);
  EXPECT_EQ(migrateParagraphIndentSpaces(false, 0, false), 2);
  EXPECT_EQ(migrateParagraphIndentSpaces(true, 0, false), 0);
  EXPECT_EQ(migrateParagraphIndentSpaces(true, 2, true), 2);
  EXPECT_EQ(migrateParagraphIndentSpaces(true, 5, false), 5);
  EXPECT_EQ(migrateParagraphIndentSpaces(true, -1, false), 0);
  EXPECT_EQ(migrateParagraphIndentSpaces(true, 300, false), 5);
}

TEST(TextSpacingLayout, TrackingSeparatesCjkTokensAndScalesWordSpaces) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Left;
  style.textIndentDefined = true;
  ParsedText text(false, style, 0);
  text.addWord("一二三", EpdFontFamily::REGULAR);
  text.addWord("四五", EpdFontFamily::REGULAR);
  unsigned lines = 0;
  text.layoutAndExtractLines(
      renderer, 0, 200,
      [&](std::unique_ptr<TextBlock> line, auto) {
        ++lines;
        ASSERT_EQ(line->wordCount(), 5);
        EXPECT_EQ(line->wordXpos(0), 0);
        EXPECT_EQ(line->wordXpos(1), 7);  // 8 px glyph, -1 px tracking
        EXPECT_EQ(line->wordXpos(2), 14);
        EXPECT_EQ(line->wordXpos(3), 28);  // 8 px glyph plus 150% of a 4 px space, no tracking
        EXPECT_EQ(line->wordXpos(4), 35);
      },
      true, -1, 150);
  EXPECT_EQ(lines, 1u);
  EXPECT_EQ(renderer.getTextAdvanceX(0, "ab", EpdFontFamily::REGULAR), 16);
  EXPECT_EQ(renderer.getSpaceWidth(0, EpdFontFamily::REGULAR), 4);
}

TEST(TextSpacingLayout, WordSpacingChangesWrapThreshold) {
  GfxRenderer renderer;
  for (uint8_t percent : {50, 100, 125, 200}) {
    BlockStyle style;
    style.alignment = CssTextAlign::Left;
    style.textIndentDefined = true;
    ParsedText text(false, style, 0);
    text.addWord("ab", EpdFontFamily::REGULAR);
    text.addWord("cd", EpdFontFamily::REGULAR);
    unsigned lines = 0;
    text.layoutAndExtractLines(renderer, 0, 36, [&](std::unique_ptr<TextBlock>, auto) { ++lines; }, true, 0, percent);
    EXPECT_EQ(lines, percent > 100 ? 2u : 1u);  // 16 + 16 + scaled 4 px space
  }
}

TEST(TextSpacingLayout, CachedPageRestoresSpacing) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Left;
  style.textIndentDefined = true;
  ParsedText text(false, style);
  text.addWord("一二三", EpdFontFamily::REGULAR);
  text.addWord("四五", EpdFontFamily::REGULAR);
  const auto path = (std::filesystem::temp_directory_path() / "crosspoint-text-spacing.bin").string();
  unsigned lines = 0;
  text.layoutAndExtractLines(
      renderer, 0, 200,
      [&](std::unique_ptr<TextBlock> line, auto) {
        ++lines;
        Page page;
        page.elements.push_back(std::make_unique<PageLine>(std::move(line), 4, 12));
        const auto* original = static_cast<const PageLine&>(*page.elements[0]).getBlock();
        {
          HalFile file;
          ASSERT_TRUE(file.open(path.c_str(), "wb"));
          ASSERT_TRUE(page.serialize(file));
        }
        HalFile file;
        ASSERT_TRUE(file.open(path.c_str(), "rb"));
        auto cachedPage = Page::deserialize(file);
        ASSERT_NE(cachedPage, nullptr);
        ASSERT_EQ(cachedPage->elements.size(), 1);
        const auto* cached = static_cast<const PageLine&>(*cachedPage->elements[0]).getBlock();
        ASSERT_NE(cached, nullptr);
        EXPECT_EQ(cached->getBlockStyle().characterSpacing, -2);
        ASSERT_EQ(cached->wordCount(), 5);
        EXPECT_EQ(cached->wordXpos(3) - cached->wordXpos(2), 10);  // 8 + half-width space
        EXPECT_EQ(file.position(), file.size());
        ASSERT_EQ(cached->wordCount(), original->wordCount());
        for (uint16_t i = 0; i < original->wordCount(); ++i) EXPECT_EQ(cached->wordXpos(i), original->wordXpos(i));
      },
      true, -2, 50);
  EXPECT_EQ(lines, 1u);
  std::filesystem::remove(path);
}

TEST_F(ChapterHtmlSlimParserTest, ParserAppliesTextSpacingToParagraphs) {
  parser.setTextSpacing(-1, 150);
  parser.beginParse();
  ChapterHtmlSlimParser::startElement(&parser, "p", nullptr);
  const std::string text = "\xe4\xb8\x80\xe4\xba\x8c\xe4\xb8\x89 \xe5\x9b\x9b\xe4\xba\x94";  // 一二三 四五
  ChapterHtmlSlimParser::characterData(&parser, text.c_str(), static_cast<int>(text.size()));
  ChapterHtmlSlimParser::endElement(&parser, "p");
  parser.makePages();
  ASSERT_NE(parser.currentPage, nullptr);
  unsigned lines = 0;
  for (const auto& element : parser.currentPage->elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& block = *static_cast<const PageLine&>(*element).getBlock();
    ++lines;
    ASSERT_EQ(block.wordCount(), 5);
    EXPECT_EQ(block.getBlockStyle().characterSpacing, -1);
    EXPECT_EQ(block.wordXpos(1) - block.wordXpos(0), 7);   // 8 px glyph, -1 px tracking
    EXPECT_EQ(block.wordXpos(3) - block.wordXpos(2), 14);  // glyph plus 150% of a 4 px space
  }
  EXPECT_EQ(lines, 1u);
}

TEST(KoreanLayout, HangulWordsStayWholeAndWrapAtSpaces) {
  GfxRenderer renderer;
  {
    BlockStyle style;
    style.alignment = CssTextAlign::Left;
    style.textIndentDefined = true;
    ParsedText text(false, style, 0);
    text.addWord("가나다", EpdFontFamily::REGULAR);
    text.addWord("라마", EpdFontFamily::REGULAR);
    text.addWord("3개를", EpdFontFamily::REGULAR);
    text.addWord("iPhone을", EpdFontFamily::REGULAR);
    std::vector<std::vector<std::string>> lines;
    text.layoutAndExtractLines(renderer, 0, 60, [&](std::unique_ptr<TextBlock> line, auto) {
      auto& words = lines.emplace_back();
      for (uint16_t i = 0; i < line->wordCount(); ++i) words.emplace_back(line->wordText(i));
    });
    // 가나다 라마 is 24 + 4 + 16 px; adding 3개를 would need 72 px, and no break exists inside it.
    const std::vector<std::vector<std::string>> expected{{"가나다", "라마"}, {"3개를"}, {"iPhone을"}};
    EXPECT_EQ(lines, expected);
  }
}

TEST(KoreanLayout, JustifiedHangulStretchesOnlyWordSpaces) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Justify;
  style.textIndentDefined = true;
  ParsedText text(false, style, 0);
  for (const char* word : {"가나", "다라", "마바", "사아"}) text.addWord(word, EpdFontFamily::REGULAR);
  unsigned lines = 0;
  text.layoutAndExtractLines(renderer, 0, 60, [&](std::unique_ptr<TextBlock> line, auto) {
    if (lines++ != 0) return;
    // 3 x 16 px words + 2 x 4 px spaces leave 4 px, split across the two spaces only.
    ASSERT_EQ(line->wordCount(), 3);
    EXPECT_EQ(line->wordXpos(0), 0);
    EXPECT_EQ(line->wordXpos(1), 22);
    EXPECT_EQ(line->wordXpos(2), 44);
  });
  EXPECT_EQ(lines, 2u);
}

TEST(KoreanLayout, HangulGluedAcrossInlineStyleIsUnbreakable) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Justify;
  style.textIndentDefined = true;
  ParsedText text(false, style);
  text.addWord("가나", EpdFontFamily::REGULAR);
  text.addWord("한국", EpdFontFamily::REGULAR);
  text.addWord("어", EpdFontFamily::BOLD, false, /*attachToPrevious=*/true);
  std::vector<std::vector<std::string>> lines;
  text.layoutAndExtractLines(renderer, 0, 40, [&](std::unique_ptr<TextBlock> line, auto) {
    auto& words = lines.emplace_back();
    for (uint16_t i = 0; i < line->wordCount(); ++i) words.emplace_back(line->wordText(i));
  });
  // 가나 한국 fits in 36 px, but 어 is glued to 한국, so the whole word moves down.
  const std::vector<std::vector<std::string>> expected{{"가나"}, {"한국", "어"}};
  EXPECT_EQ(lines, expected);
}

// ---- Whole chapters through expat (the firmware's expat, firmware flags) ----
namespace {

struct LaidLine {
  int page = 0;
  int y = 0;
  int x = 0;  // first word, including the block's left inset
  std::vector<std::string> words;
  std::string text() const {
    std::string joined;
    for (const auto& w : words) joined += w;
    return joined;
  }
};

struct ChapterLayout {
  bool ok = false;
  std::vector<LaidLine> lines;
  std::map<std::string, int> anchors;
  int pageWithText(const std::string& text) const {
    for (const auto& l : lines)
      if (l.text().find(text) != std::string::npos) return l.page;
    return -1;
  }
};

struct ChapterOptions {
  uint8_t indent = 0;
  uint8_t paragraphSpacing = 0;
  bool css = true;  // 内嵌样式: inline style= is read only with a CSS parser
  uint16_t width = 480;
  uint16_t height = 800;
  std::vector<std::string> breakAnchors;  // contents anchors that start a page
  std::vector<std::string> otherTocAnchors;
};

// Lays `bytes` out as one chapter file and returns its text lines in reading order. With a
// yieldCheck it is driven step by step like a background build, counting the steps.
ChapterLayout layoutChapter(const std::string& bytes, const ChapterOptions& options = {},
                            const std::function<bool()>& yieldCheck = nullptr, int* steps = nullptr) {
  static int serial = 0;
  const std::string path =
      (std::filesystem::temp_directory_path() / ("uf2-chapter-" + std::to_string(serial++) + ".xhtml")).string();
  {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
  }
  GfxRenderer renderer;
  CssParser css{""};
  ChapterLayout layout;
  int page = 0;
  {
    ChapterHtmlSlimParser parser(
        nullptr, path, renderer, 0, 1.0f, options.paragraphSpacing, static_cast<uint8_t>(CssTextAlign::Left),
        options.width, options.height, false,
        [&](std::unique_ptr<Page> p, uint16_t, uint16_t, uint32_t) {
          for (const auto& element : p->elements) {
            if (element->getTag() != TAG_PageLine) continue;
            const TextBlock& block = *static_cast<const PageLine&>(*element).getBlock();
            LaidLine line;
            line.page = page;
            line.y = element->yPos;
            line.x = element->xPos + (block.wordCount() ? block.wordXpos(0) : 0);
            for (uint16_t i = 0; i < block.wordCount(); ++i) line.words.emplace_back(block.wordText(i));
            layout.lines.push_back(std::move(line));
          }
          ++page;
        },
        options.css, "", "", 0, options.breakAnchors, nullptr, options.css ? &css : nullptr);
    parser.setParagraphIndentSpaces(options.indent);
    parser.setOtherTocAnchors(options.otherTocAnchors);
    if (!yieldCheck) {
      layout.ok = parser.parseAndBuildPages();
    } else if (parser.beginParse()) {
      parser.setYieldCheck(yieldCheck);
      for (;;) {
        const auto status = parser.parseStep();
        if (steps) ++*steps;
        if (status == ChapterHtmlSlimParser::ParseStatus::Error) break;
        if (status == ChapterHtmlSlimParser::ParseStatus::Done) {
          layout.ok = parser.finishParse();
          break;
        }
      }
    }
    for (const auto& [id, pg] : parser.getAnchors()) layout.anchors.emplace(id, pg);
  }
  std::filesystem::remove(path);
  return layout;
}

std::string xhtml(const std::string& body) {
  return "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title>"
         "</head><body>" +
         body + "</body></html>";
}

const std::string kIdeoSpace = "\xe3\x80\x80";  // U+3000

}  // namespace

// A book that indents in the text itself ("　　正文", common in converted Chinese books and TXT) gets
// one indentation, the reader's: on = N cells, off = none; never the text's plus the setting's.
TEST(ParagraphIndentation, SourceIndentationGivesWayToTheSetting) {
  for (const bool css : {true, false}) {
    for (const uint8_t indent : {0, 2}) {
      for (const std::string& lead : {kIdeoSpace + kIdeoSpace, std::string("&#160;&#160;&#160;&#160;"),
                                      std::string("\n  ") + kIdeoSpace + " " + kIdeoSpace, std::string("")}) {
        const auto layout = layoutChapter(xhtml("<p>" + lead + "正文开始</p>"), {indent, 0, css});
        ASSERT_TRUE(layout.ok);
        ASSERT_FALSE(layout.lines.empty());
        EXPECT_EQ(layout.lines[0].x, kCell * indent) << css << " " << lead;
        EXPECT_EQ(layout.lines[0].text(), "正文开始") << lead;
      }
    }
  }
}

// The old TXT conversion's <p style="text-indent:0">　　: with 内嵌样式 off the style was ignored and the
// text's two cells came on top of the setting. Now both ways give exactly the setting.
TEST(ParagraphIndentation, EmbeddedStyleOffNoLongerDoublesTheIndent) {
  for (const bool css : {true, false}) {
    const auto layout =
        layoutChapter(xhtml("<p style=\"text-indent:0\">" + kIdeoSpace + kIdeoSpace + "正文</p>"), {2, 0, css});
    ASSERT_TRUE(layout.ok);
    ASSERT_FALSE(layout.lines.empty());
    EXPECT_EQ(layout.lines[0].x, 2 * kCell) << css;
  }
}

// A run wider than four cells positions the line (a signature, a date): it stays text.
TEST(ParagraphIndentation, WidePositioningRunsAreKept) {
  std::string lead;
  for (int i = 0; i < 6; ++i) lead += kIdeoSpace;
  const auto layout = layoutChapter(xhtml("<p>" + lead + "落款</p>"), {2, 0, true});
  ASSERT_TRUE(layout.ok);
  ASSERT_FALSE(layout.lines.empty());
  EXPECT_EQ(layout.lines[0].text(), lead + "落款");
}

// CSS text-indent from the book: 2em does not survive 首行缩进 off, 0 does not survive on; a hanging
// indent stays.
TEST(ParagraphIndentation, BookCssIndentFollowsTheSetting) {
  const auto off = layoutChapter(xhtml("<p style=\"text-indent:2em\">正文</p>"), {0, 0, true});
  ASSERT_TRUE(off.ok);
  EXPECT_EQ(off.lines.at(0).x, 0);
  const auto on = layoutChapter(xhtml("<p style=\"text-indent:0\">正文</p>"), {2, 0, true});
  ASSERT_TRUE(on.ok);
  EXPECT_EQ(on.lines.at(0).x, 2 * kCell);
  const auto hanging =
      layoutChapter(xhtml("<p style=\"margin-left:2em; text-indent:-2em\">注释正文</p>"), {2, 0, true});
  ASSERT_TRUE(hanging.ok);
  EXPECT_EQ(hanging.lines.at(0).x, 0);  // 24 px inset (2em of the 12 px ascender) minus the same hang
}

// ---- 段间距 ----

// Five levels: 0, 1/4, 1/2, 3/4, 1 line (the fixture's line is 16 px) between paragraphs.
TEST(ParagraphSpacing, LevelsAddQuarterLinesBetweenParagraphs) {
  EXPECT_EQ(paragraphGapPx(16, 0), 0);
  EXPECT_EQ(paragraphGapPx(16, 2), 8);
  EXPECT_EQ(paragraphGapPx(16, 4), 16);
  EXPECT_EQ(paragraphGapPx(16, 9), 16);  // clamped
  EXPECT_EQ(paragraphGapPx(30, 1), 7);
  for (uint8_t level = 0; level <= ReaderRenderSpec::PARAGRAPH_SPACING_MAX; ++level) {
    const auto layout = layoutChapter(xhtml("<p>一</p><p>二</p><p>三</p>"), {0, level, true});
    ASSERT_TRUE(layout.ok);
    ASSERT_EQ(layout.lines.size(), 3u);
    EXPECT_EQ(layout.lines[0].y, 0);
    EXPECT_EQ(layout.lines[1].y - layout.lines[0].y, 16 + 4 * level) << int(level);
    EXPECT_EQ(layout.lines[2].y - layout.lines[1].y, 16 + 4 * level) << int(level);
  }
}

// The book's paragraph margins collapse with each other and with the setting, so a book with
// p { margin: 0.5em 0 } (6 px here) no longer gets 6 + 6 + half a line between paragraphs, and the
// setting can make the gap smaller as well as larger.
TEST(ParagraphSpacing, BookMarginsCollapseWithTheSetting) {
  const std::string body = "<p style=\"margin:0.5em 0\">一</p><p style=\"margin:0.5em 0\">二</p>";
  for (const auto& [level, gap] : std::vector<std::pair<uint8_t, int>>{{0, 6}, {1, 6}, {2, 8}, {4, 16}}) {
    const auto layout = layoutChapter(xhtml(body), {0, level, true});
    ASSERT_TRUE(layout.ok);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_EQ(layout.lines[0].y, 6);  // the first paragraph's own top margin
    EXPECT_EQ(layout.lines[1].y - layout.lines[0].y, 16 + gap) << int(level);
  }
  // A larger top margin than the gap left above it adds only the difference.
  const auto big = layoutChapter(xhtml("<p>一</p><p style=\"margin-top:2em\">二</p>"), {0, 2, true});
  ASSERT_TRUE(big.ok);
  EXPECT_EQ(big.lines.at(1).y - big.lines.at(0).y, 16 + 24);
  // Without the book's style only the setting counts.
  const auto plain = layoutChapter(xhtml(body), {0, 0, false});
  ASSERT_TRUE(plain.ok);
  EXPECT_EQ(plain.lines.at(1).y - plain.lines.at(0).y, 16);
}

TEST(ParagraphSpacing, MigratesTheOldSwitch) {
  EXPECT_EQ(migrateParagraphSpacingLevel(false, 0, true), 2);  // 段落额外间距 on = half a line
  EXPECT_EQ(migrateParagraphSpacingLevel(false, 0, false), 0);
  EXPECT_EQ(migrateParagraphSpacingLevel(true, 3, true), 3);
  EXPECT_EQ(migrateParagraphSpacingLevel(true, 0, true), 0);
  EXPECT_EQ(migrateParagraphSpacingLevel(true, 9, false), 4);
  EXPECT_EQ(migrateParagraphSpacingLevel(true, -1, true), 0);
}

// ---- 精排 books: HTML entities, GBK, more block elements ----

namespace {
std::string allText(const ChapterLayout& layout) {
  std::string text;
  for (const auto& line : layout.lines) text += line.text() + "|";
  return text;
}
// A no-break space is laid out as its own glued " " token.
const std::string kNbsp = " ";
}  // namespace

// EPUB 3's <!DOCTYPE html>, no DOCTYPE, a lowercase one, standalone="yes": an HTML entity used to be a
// fatal "undefined entity" and the chapter failed to index. Now each reaches the entity table.
TEST(HandMadeBooks, HtmlEntitiesWithoutAnExternalDtd) {
  const std::string body = "<body><p>一&nbsp;二&mdash;三&hellip;&ldquo;四&rdquo;</p></body></html>";
  for (const std::string& prolog :
       {std::string("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"), std::string(""),
        std::string("<?xml version=\"1.0\"?><!-- made by hand --><!doctype html>"),
        std::string("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<!DOCTYPE html>"),
        std::string("\xEF\xBB\xBF<!DOCTYPE html [ <!ENTITY own \"x\"> ]>"),
        std::string("<!DOCTYPE html PUBLIC \"-//W3C//DTD XHTML 1.1//EN\" "
                    "\"http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd\">")}) {
    const std::string doc = prolog + "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head>" + body;
    const auto layout = layoutChapter(doc);
    ASSERT_TRUE(layout.ok) << prolog;
    EXPECT_EQ(allText(layout), "一" + kNbsp + "二—三…“四”|") << prolog;
  }
}

// The prolog rewrite itself: the DTD is named once, the rest of the document is untouched.
TEST(HandMadeBooks, PrologRewrite) {
  const auto rewrite = [](const std::string& head) {
    const auto prolog = xmlcompat::scanProlog(head);
    EXPECT_EQ(prolog.state, xmlcompat::Prolog::State::Root) << head;
    return xmlcompat::rewriteProlog(head, prolog);
  };
  const std::string pub = xmlcompat::kXhtmlExternalId;
  EXPECT_EQ(rewrite("<!DOCTYPE html><html><p>&nbsp;</p>"), "<!DOCTYPE html " + pub + "><html><p>&nbsp;</p>");
  EXPECT_EQ(rewrite("<!doctype html>\n<html>"), "<!DOCTYPE html " + pub + ">\n<html>");
  EXPECT_EQ(rewrite("<?xml version='1.0'?>\n<html>"), "<?xml version='1.0'?>\n<!DOCTYPE html " + pub + "><html>");
  EXPECT_EQ(rewrite("<?xml version='1.0' standalone='yes'?><html>"),
            "<?xml version='1.0' standalone='no'?><!DOCTYPE html " + pub + "><html>");
  EXPECT_EQ(rewrite("<!DOCTYPE html [<!ENTITY a \"b\">]><html>"), "<!DOCTYPE html " + pub + " [<!ENTITY a \"b\">]><html>");
  const std::string declared = "<!DOCTYPE html SYSTEM \"about:legacy-compat\"><html>";
  EXPECT_EQ(rewrite(declared), declared);
  EXPECT_EQ(xmlcompat::scanProlog("<?xml version='1.0'?><!-- unfinished").state, xmlcompat::Prolog::State::NeedMore);
  EXPECT_EQ(xmlcompat::scanProlog("<htm").state, xmlcompat::Prolog::State::NeedMore);
  EXPECT_EQ(xmlcompat::scanProlog("text<html>").state, xmlcompat::Prolog::State::Unusable);
}

// Early Chinese EPUB tools wrote GBK / GB2312 XHTML, which expat alone rejects.
TEST(HandMadeBooks, GbkChapter) {
  // 中文段落 in GBK: D6D0 CEC4 B6CE C2E4; 。 A1A3; a trail byte in the ASCII range: 丂 = 81 40.
  const std::string gbkText = "\xD6\xD0\xCE\xC4\xB6\xCE\xC2\xE4\xA1\xA3\x81\x40";
  for (const std::string& name : {"gbk", "GB2312", "gb18030"}) {
    const std::string doc = "<?xml version=\"1.0\" encoding=\"" + name +
                            "\"?>\n<!DOCTYPE html><html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title>"
                            "</head><body><p>" +
                            gbkText + "&nbsp;</p></body></html>";
    const auto layout = layoutChapter(doc);
    ASSERT_TRUE(layout.ok) << name;
    EXPECT_EQ(allText(layout), "中文段落。丂" + kNbsp + "|") << name;
  }
}

// <pre> keeps its lines and their leading spaces, takes no 首行缩进 and no paragraph gap between its
// lines; the paragraph after it is indented and spaced as usual.
TEST(HandMadeBooks, PreKeepsLineBreaks) {
  const auto layout = layoutChapter(
      xhtml("<pre>\nint main() {\n  return 0;\n\n}\n</pre><p>正文</p>"), {2, 2, true});
  ASSERT_TRUE(layout.ok);
  ASSERT_EQ(layout.lines.size(), 5u) << allText(layout);
  EXPECT_EQ(layout.lines[0].text(), "intmain(){");
  EXPECT_EQ(layout.lines[0].x, 0);
  EXPECT_EQ(layout.lines[1].text(), "  return0;");  // two no-break spaces, then the code
  EXPECT_EQ(layout.lines[1].words.at(0), " ");
  EXPECT_EQ(layout.lines[2].text(), " ");  // the empty line keeps its height
  EXPECT_EQ(layout.lines[3].text(), "}");
  for (int i = 1; i < 4; ++i) EXPECT_EQ(layout.lines[i].y - layout.lines[i - 1].y, 16) << i;
  EXPECT_EQ(layout.lines[4].text(), "正文");
  EXPECT_EQ(layout.lines[4].y - layout.lines[3].y, 16 + 8);  // after the block: the 1/2-line 段间距
  EXPECT_EQ(layout.lines[4].x, 2 * kCell);
}

// figcaption, dt and dd no longer run into the text around them; dd is indented under its term.
TEST(HandMadeBooks, CaptionsAndDefinitionListsAreBlocks) {
  const auto layout = layoutChapter(
      xhtml("<section><figure><figcaption>图一</figcaption></figure>正文<dl><dt>术语</dt><dd>解释</dd></dl></section>"));
  ASSERT_TRUE(layout.ok);
  ASSERT_EQ(layout.lines.size(), 4u) << allText(layout);
  EXPECT_EQ(layout.lines[0].text(), "图一");
  EXPECT_EQ(layout.lines[1].text(), "正文");
  EXPECT_EQ(layout.lines[2].text(), "术语");
  EXPECT_EQ(layout.lines[2].x, 0);
  EXPECT_EQ(layout.lines[3].text(), "解释");
  EXPECT_EQ(layout.lines[3].x, 24);  // 2em of the fixture's 12 px em
}

// ---- 文字下划线 ----

// One 1 px rule per text line, under the baseline (fixture: ascender 12, line 16, so 2 px below it),
// from the first word to the end of the last; a line of spaces only (a blank <pre> line) has none.
// Drawn only while PageLine::ruledLines is on, at render time: the laid-out page is the same.
TEST(RuledLines, OneRuleUnderEachTextLine) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Left;
  ParsedText text(false, style, 0);
  for (const char* w : {"ab", "cd", "ef"}) text.addWord(w, EpdFontFamily::REGULAR);
  ParsedText blank(false, style, 0);
  blank.addWord(" ", EpdFontFamily::REGULAR);
  Page page;
  text.layoutAndExtractLines(renderer, 0, 44, [&](std::unique_ptr<TextBlock> line, auto) {
    page.elements.push_back(std::make_unique<PageLine>(std::move(line), 4, static_cast<int16_t>(16 * page.elements.size())));
  });
  blank.layoutAndExtractLines(renderer, 0, 44, [&](std::unique_ptr<TextBlock> line, auto) {
    page.elements.push_back(std::make_unique<PageLine>(std::move(line), 4, static_cast<int16_t>(16 * page.elements.size())));
  });
  ASSERT_EQ(page.elements.size(), 3u);  // "ab cd" / "ef" / " "

  PageLine::ruledLines = false;
  page.render(renderer, 0, 10, 100);
  EXPECT_TRUE(renderer.drawnLines.empty());

  PageLine::ruledLines = true;
  page.render(renderer, 0, 10, 100);
  PageLine::ruledLines = false;
  ASSERT_EQ(renderer.drawnLines.size(), 2u);
  const auto& first = renderer.drawnLines[0];
  EXPECT_EQ(first.x1, 14);               // x offset 10 + line x 4
  EXPECT_EQ(first.x2, 14 + 16 + 4 + 16 - 1);  // "ab", a space, "cd"
  EXPECT_EQ(first.y1, 100 + 12 + 2);
  EXPECT_EQ(first.y2, first.y1);
  EXPECT_EQ(first.width, 1);
  const auto& second = renderer.drawnLines[1];
  EXPECT_EQ(second.x1, 14);
  EXPECT_EQ(second.x2, 14 + 16 - 1);
  EXPECT_EQ(second.y1, 100 + 16 + 12 + 2);
}

// ---- Background steps ----

// A background step pauses after the block that used its time up (or saw a key), not at the end of a
// 1 KB buffer: asked after every block, a buffer of short paragraphs takes about one step each, and
// the pages come out as in one pass. The first buffer goes through the DOCTYPE fix-up, so a pause
// there is covered too, as is one in the file's last buffer.
TEST(BackgroundSteps, PauseInsideABufferKeepsTheLayout) {
  std::string body;
  for (int i = 0; i < 120; ++i) body += "<p>第" + std::to_string(i) + "段&nbsp;床前明月光，疑是地上霜。</p>";
  const std::string doc =
      "<!DOCTYPE html>\n<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head><body>" + body +
      "</body></html>";
  ChapterOptions options;
  options.height = 200;
  const auto whole = layoutChapter(doc, options);
  ASSERT_TRUE(whole.ok);
  ASSERT_GE(whole.lines.size(), 120u);
  ASSERT_GE(whole.lines.back().page, 9);

  int steps = 0;
  const auto paused = layoutChapter(doc, options, [] { return true; }, &steps);
  ASSERT_TRUE(paused.ok);
  EXPECT_GE(steps, 120);
  ASSERT_EQ(paused.lines.size(), whole.lines.size());
  for (size_t i = 0; i < whole.lines.size(); ++i) {
    EXPECT_EQ(paused.lines[i].page, whole.lines[i].page) << i;
    EXPECT_EQ(paused.lines[i].y, whole.lines[i].y) << i;
    EXPECT_EQ(paused.lines[i].x, whole.lines[i].x) << i;
    EXPECT_EQ(paused.lines[i].text(), whole.lines[i].text()) << i;
  }

  // Never told to stop: whole buffers, as before.
  int bufferSteps = 0;
  const auto quiet = layoutChapter(doc, options, [] { return false; }, &bufferSteps);
  ASSERT_TRUE(quiet.ok);
  EXPECT_EQ(quiet.lines.size(), whole.lines.size());
  EXPECT_LE(bufferSteps, static_cast<int>(doc.size() / 1024) + 2);

  // Every third block: the pause lands wherever the work happened to be.
  int asked = 0;
  steps = 0;
  const auto sometimes = layoutChapter(doc, options, [&] { return ++asked % 3 == 0; }, &steps);
  ASSERT_TRUE(sometimes.ok);
  ASSERT_EQ(sometimes.lines.size(), whole.lines.size());
  for (size_t i = 0; i < whole.lines.size(); ++i) EXPECT_EQ(sometimes.lines[i].text(), whole.lines[i].text()) << i;
  EXPECT_GE(steps, 40);
}
// ---- v58 layout: anchors, contents breaks, headings, <br> lines, 禁则, justification ----

namespace {
// 80 px = 10 字 per line, 64 px = 4 lines per page.
ChapterOptions smallPage() {
  ChapterOptions o;
  o.width = 80;
  o.height = 64;
  return o;
}
const std::string kForty = "一二三四五六七八九十甲乙丙丁一二三四五六七八九十甲乙丙丁一二三四五六七八九十甲乙";
}  // namespace

// An id after a paragraph's last word stays on that paragraph's page; ids on empty blocks go with
// the next line (here on the next page, the first one being full); an id on a rule with the rule.
TEST(AnchorPages, ParagraphEndEmptyBlocksAndRules) {
  const auto layout = layoutChapter(
      xhtml("<p>" + kForty + "<a id=\"end\"/></p><div id=\"d1\"></div><div id=\"d2\"></div><p>下页</p>"
            "<hr id=\"rule\"/><p>尾</p>"),
      smallPage());
  ASSERT_TRUE(layout.ok);
  EXPECT_EQ(layout.pageWithText("下页"), 1);
  EXPECT_EQ(layout.anchors.at("end"), 0);
  EXPECT_EQ(layout.anchors.at("d1"), 1);
  EXPECT_EQ(layout.anchors.at("d2"), 1);
  EXPECT_EQ(layout.anchors.at("rule"), 1);
}

// Only the contents anchors handed over as page breaks (a file's top-level entries) start a page;
// the others are recorded where they stand, a section heading mid-page included.
TEST(AnchorPages, OnlyTopLevelContentsEntriesStartAPage) {
  auto o = smallPage();
  o.breakAnchors = {"c2"};
  o.otherTocAnchors = {"s1"};
  const auto layout =
      layoutChapter(xhtml("<p>一二三</p><h2 id=\"s1\">一节</h2><p>正文</p><h1><a id=\"c2\"/>二章</h1><p>又</p>"), o);
  ASSERT_TRUE(layout.ok);
  EXPECT_EQ(layout.pageWithText("一节"), 0);
  EXPECT_EQ(layout.anchors.at("s1"), 0);
  EXPECT_EQ(layout.pageWithText("二章"), 1);
  EXPECT_EQ(layout.anchors.at("c2"), 1);
  EXPECT_EQ(layout.pageWithText("又"), 1);
}

// <span id> note targets are recorded; Kobo's per-sentence spans are not.
TEST(AnchorPages, SpanTargetsButNotKoboSpans) {
  const auto layout = layoutChapter(xhtml("<p><span id=\"kobo.1.1\">前</span><span id=\"fn9\">注九</span></p>"));
  ASSERT_TRUE(layout.ok);
  EXPECT_EQ(layout.anchors.count("kobo.1.1"), 0u);
  EXPECT_EQ(layout.anchors.count("fn9"), 1u);
}

// After a <br> in running text the line continues the paragraph (no 首行缩进); <br/><br/> still
// starts a new paragraph (web novels), and so does a line the source indents itself.
TEST(BrLines, ContinuationLinesAreNotIndented) {
  ChapterOptions o;
  o.indent = 2;
  const auto layout =
      layoutChapter(xhtml("<p>第一行<br/>第二行<br/><br/>新段落<br/>" + kIdeoSpace + kIdeoSpace + "自带缩进</p>"), o);
  ASSERT_TRUE(layout.ok);
  std::map<std::string, int> x;
  for (const auto& line : layout.lines) x[line.text()] = line.x;
  EXPECT_EQ(x.at("第一行"), 16);
  EXPECT_EQ(x.at("第二行"), 0);
  EXPECT_EQ(x.at("新段落"), 16);
  EXPECT_EQ(x.at("自带缩进"), 16);
}

namespace {
std::vector<std::string> cjkLines(const std::string& run, const int width, std::vector<int>* rights = nullptr,
                                  const CssTextAlign align = CssTextAlign::Left) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = align;
  ParsedText text(false, style, 0);
  text.addWord(run, EpdFontFamily::REGULAR);
  std::vector<std::string> lines;
  text.layoutAndExtractLines(renderer, 0, width, [&](std::unique_ptr<TextBlock> line, auto) {
    std::string s;
    for (uint16_t i = 0; i < line->wordCount(); ++i) s += line->wordText(i);
    lines.push_back(s);
    if (rights && line->wordCount()) {
      const uint16_t last = line->wordCount() - 1;
      rights->push_back(line->wordXpos(last) +
                        renderer.getTextAdvanceX(0, line->wordText(last), EpdFontFamily::REGULAR));
    }
  });
  return lines;
}
}  // namespace

// CLREQ basic level: 间隔号 / 连接号 / 分隔号 (and ja 々 ー, small kana) never start a line, 〝 ｢ never end one.
TEST(CjkLines, MoreMarksObeyKinsoku) {
  for (const std::string mark : {"·", "・", "～", "–", "／", "〟", "％", "々", "ー", "ょ"}) {
    const auto lines = cjkLines("一二三四五" + mark + "六七八九", 40);
    ASSERT_GE(lines.size(), 2u) << mark;
    EXPECT_NE(lines[1].compare(0, mark.size(), mark), 0) << mark << " starts a line";
  }
  for (const std::string mark : {"〝", "｢"}) {
    const auto lines = cjkLines("一二三四" + mark + "五六七八", 40);
    ASSERT_FALSE(lines.empty());
    EXPECT_FALSE(lines[0].size() >= mark.size() && lines[0].compare(lines[0].size() - mark.size(), mark.size(), mark) == 0)
        << mark << " ends a line";
  }
}

// 100 px holds 12.5 字: the 4 px left over go a pixel each to the first gaps, so every justified line
// ends at the margin (they used to stop 4 px short).
TEST(CjkLines, JustifiedLinesEndAtTheMargin) {
  std::vector<int> rights;
  const auto lines = cjkLines(kForty + kForty, 100, &rights, CssTextAlign::Justify);
  ASSERT_GE(lines.size(), 3u);
  for (size_t i = 0; i + 1 < lines.size(); ++i) EXPECT_EQ(rights[i], 100) << lines[i];
}
// ---- Page records: few calls per line, same format ----

// A line's record comes back whole (words, positions, ruby, style) in a handful of reads -- packed fields,
// the ruby lengths in one block -- where field by field it took about forty (each a locked card call on
// SiFli). A word with ruby in the middle falls back to reading the rest of the ruby block word by word.
TEST(PageRecords, LineRecordsComeBackWholeInFewReads) {
  GfxRenderer renderer;
  BlockStyle style;
  style.alignment = CssTextAlign::Left;
  style.marginLeft = 7;
  style.paddingTop = 2;
  style.textIndent = 3;
  style.textIndentDefined = true;
  style.isRtl = false;
  const auto path = (std::filesystem::temp_directory_path() / "uf2-page-record.bin").string();
  for (const bool withRuby : {false, true}) {
    ParsedText text(false, style, 0);
    for (const char* w : {"ab", "cd", "ef", "gh"}) text.addWord(w, EpdFontFamily::REGULAR);
    if (withRuby) text.setRubyForWordAt(2, "ruby");
    std::unique_ptr<TextBlock> original;
    text.layoutAndExtractLines(renderer, 0, 480, [&](std::unique_ptr<TextBlock> line, auto) { original = std::move(line); });
    ASSERT_NE(original, nullptr);
    const TextBlock* before = original.get();
    Page page;
    page.elements.push_back(std::make_unique<PageLine>(std::move(original), 4, 12));
    {
      HalFile file;
      ASSERT_TRUE(file.open(path.c_str(), "wb"));
      ASSERT_TRUE(page.serialize(file));
    }
    HalFile file;
    ASSERT_TRUE(file.open(path.c_str(), "rb"));
    HalFile::readCalls = 0;
    const auto cached = Page::deserialize(file);
    ASSERT_NE(cached, nullptr);
    EXPECT_EQ(file.position(), file.size());
    EXPECT_LE(HalFile::readCalls, withRuby ? 13 : 10) << "reads for one line";
    const TextBlock& back = *static_cast<const PageLine&>(*cached->elements.at(0)).getBlock();
    ASSERT_EQ(back.wordCount(), before->wordCount());
    for (uint16_t i = 0; i < back.wordCount(); ++i) {
      EXPECT_STREQ(back.wordText(i), before->wordText(i));
      EXPECT_EQ(back.wordXpos(i), before->wordXpos(i));
    }
    EXPECT_EQ(back.getRubyTexts(), before->getRubyTexts());
    if (withRuby) {
      ASSERT_EQ(back.getRubyTexts().size(), 4u);
      EXPECT_EQ(back.getRubyTexts()[2], "ruby");
    }
    EXPECT_EQ(back.getBlockStyle().marginLeft, 7);
    EXPECT_EQ(back.getBlockStyle().paddingTop, 2);
    EXPECT_EQ(back.getBlockStyle().textIndent, 3);
    EXPECT_TRUE(back.getBlockStyle().textIndentDefined);
  }
  std::filesystem::remove(path);
}