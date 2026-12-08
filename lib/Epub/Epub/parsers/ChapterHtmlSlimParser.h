#pragma once
#include <bobo/storage.h>
#include <WeReadPrivateCache.h>
#include <expat.h>

#include <algorithm>
#include <array>
#include <climits>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "Epub/FootnoteEntry.h"
#include "Epub/ParsedText.h"
#include "Epub/blocks/ImageBlock.h"
#include "Epub/blocks/TextBlock.h"
#include "Epub/css/CssParser.h"
#include "Epub/css/CssStyle.h"
#include "XmlCompat.h"

class Page;
class GfxRenderer;
class Epub;

#define MAX_WORD_SIZE 200

class ChapterHtmlSlimParser {
  std::shared_ptr<Epub> epub;
  const std::string& filepath;
  GfxRenderer& renderer;
  std::function<void(std::unique_ptr<Page>, uint16_t, uint16_t, uint32_t)> completePageFn;
  std::function<void()> popupFn;  // Popup callback
  bool imagePopupFired = false;   // popupFn fired for the first image probe (single-shot)
  int depth = 0;
  int skipUntilDepth = INT_MAX;
  int boldUntilDepth = INT_MAX;
  int italicUntilDepth = INT_MAX;
  // buffer for building up words from characters, will auto break if longer than this
  // leave one char at end for null pointer
  char partWordBuffer[MAX_WORD_SIZE + 1] = {};
  int partWordBufferIndex = 0;
  // Indentation the source text carries at a paragraph start (full-width / no-break spaces) dropped so
  // far for the current block, in quarter cells; 首行缩进 replaces it.
  uint8_t leadIndentDropped = 0;
  // <pre>: the depth it opened at (-1 = not inside one). Its text keeps line breaks (one block per
  // line, no 首行缩进, no paragraph gap between lines) and leading spaces.
  int preDepth_ = -1;
  bool preLineStart_ = false;    // nothing but leading spaces on the current <pre> line yet
  bool preSkipNewline_ = false;  // a newline right after <pre> is not a line (HTML)
  bool suppressBlockGap_ = false;
  bool nextWordContinues = false;  // true when next flushed word attaches to previous (inline element boundary)
  std::unique_ptr<ParsedText> currentTextBlock = nullptr;
  // Ruby text state
  bool inRuby = false;
  int rubyStartWordIndex = -1;
  bool collectingRubyText = false;
  std::string rubyTextBuffer;
  std::unique_ptr<Page> currentPage = nullptr;
  int16_t currentPageNextY = 0;
  // The vertical gap the last finished block left below itself (its bottom margin or the 段间距, the
  // larger), while nothing has been placed after it on the same page: the next block's top margin
  // collapses into it instead of adding to it.
  int16_t trailingGap_ = 0;
  int16_t trailingGapEndY_ = -1;
  int trailingGapPage_ = -1;
  int fontId;
  float lineCompression;
  uint8_t paragraphSpacing;  // 段间距, quarter lines
  uint8_t paragraphIndentSpaces = 2;
  int8_t characterSpacing = 0;
  uint8_t wordSpacingPercent = 100;
  uint8_t paragraphAlignment;
  uint16_t viewportWidth;
  uint16_t viewportHeight;
  bool focusReadingEnabled;
  const CssParser* cssParser;
  bool embeddedStyle;
  uint8_t imageRendering;
  std::string contentBase;
  std::string imageBasePath;
  int imageCounter = 0;

  // Style tracking (replaces depth-based approach)
  struct StyleStackEntry {
    int depth = 0;
    bool hasBold = false, bold = false;
    bool hasItalic = false, italic = false;
    bool hasTextDecoration = false;
    CssTextDecoration textDecoration = CssTextDecoration::None;
    bool hasDirection = false;
    CssTextDirection direction = CssTextDirection::Ltr;
    bool setsParagraphDirection = false;
    bool hasTextAlign = false;
    CssTextAlign textAlign = CssTextAlign::Left;
    bool hasSup = false, sup = false;
    bool hasSub = false, sub = false;
  };
  std::vector<StyleStackEntry> inlineStyleStack;
  std::vector<BlockStyle> blockStyleStack;  // accumulated block styles from open ancestor elements
  CssStyle currentCssStyle;
  bool effectiveBold = false;
  bool effectiveItalic = false;
  CssTextDecoration effectiveTextDecoration = CssTextDecoration::None;
  bool effectiveDirectionDefined = false;
  CssTextDirection effectiveDirection = CssTextDirection::Ltr;
  bool effectiveTextAlignDefined = false;
  CssTextAlign effectiveTextAlign = CssTextAlign::Left;
  bool effectiveSup = false;
  bool effectiveSub = false;
  static constexpr size_t MAX_GRID_TABLE_COLUMNS = 4;
  static constexpr size_t MAX_GRID_TABLE_CELL_WORDS = 32;
  static constexpr size_t MAX_GRID_TABLE_CELL_BYTES = 512;
  int tableDepth = 0;
  bool insideTableCell = false;
  bool tableRowStacked = false;
  bool tableRowRtl = false;
  uint16_t tableRowsSpannedRemaining = 0;
  size_t tableCellTextBytes = 0;
  std::vector<std::unique_ptr<ParsedText>> tableRowCells;
  std::array<std::vector<std::unique_ptr<TextBlock>>, MAX_GRID_TABLE_COLUMNS> tableCellLines;
  std::vector<uint32_t> tableLineVisibleOffsets;
  bool listItemBulletOnly = false;  // true when currentTextBlock has only the <li> bullet

  // Tracks the innermost open <ul>/<ol> so <li> knows whether to number itself,
  // bullet itself, or (list-style-type: none) emit no marker at all. Pushed on
  // <ul>/<ol> open, popped on close, so nested lists restart their own counter
  // without disturbing the parent list's.
  struct ListContext {
    bool ordered = false;    // true for <ol>, false for <ul>
    bool styleNone = false;  // true when list-style-type: none is set on this list
    int counter = 0;         // incremented before each direct <li>; used as its number when ordered
    int depth = 0;           // parser depth at open time; matches the depth seen in endElement
                             // for the same tag, so a hidden nested list's close can't pop
                             // an outer list's context
  };
  std::vector<ListContext> listStack;

  // Anchor-to-page mapping: tracks which page each HTML id attribute lands on
  int completedPageCount = 0;
  std::vector<std::pair<std::string, uint16_t>> anchorData;
  std::string pendingAnchorId;  // a block element's id, until its block starts (startNewTextBlock)
  // Ids waiting for their line, as (words of the block before the id, id): each goes on the page of
  // the line holding the word after it (addLineToPage), as footnotes do; leftovers when the block ends.
  std::vector<std::pair<int, std::string>> pendingWordAnchors;
  // A contents anchor opens the block about to be laid out: its first line starts a new page.
  bool breakBeforeBlock_ = false;
  // The block being laid out is a heading: it is not left as the last line of a page.
  bool headingBlock_ = false;
  // The block continues a paragraph after a <br>: no 首行缩进 unless its own text is indented.
  bool brContinuation_ = false;
  // The open note link holds an image: tappable over the image, listed under a label of its own.
  bool footnoteLinkHasImage_ = false;
  int imageNoteCounter_ = 0;
  std::vector<std::string> tocAnchors;    // contents anchors that start a page (the file's top-level entries)
  std::vector<std::string> keptAnchors_;  // its other contents anchors: recorded whatever the element or count
  bool isBreakAnchor(std::string_view id) const {
    return std::binary_search(tocAnchors.begin(), tocAnchors.end(), id);
  }
  bool isTocAnchor(std::string_view id) const {
    return isBreakAnchor(id) || std::binary_search(keptAnchors_.begin(), keptAnchors_.end(), id);
  }
  // An id inside running text: placed with the word that follows it.
  void placeInlineAnchor(const char* id);
  // Every id still waiting goes on the current page (a block's end, a rule or an image took its line).
  void placeAnchorsHere();
  // Ends the current page early when it holds anything (a contents anchor or a heading wants the next).
  void breakPageBefore();
  uint16_t xpathParagraphIndex = 0;
  uint16_t xpathListItemIndex = 0;
  // Canonical reading-position counter: zero-based Unicode codepoints in visible
  // <body> text. Token offsets flow through line breaking so every completed page
  // records the first source character it renders.
  uint32_t visibleTextOffset = 0;
  uint32_t partWordVisibleOffset = 0;
  uint32_t currentPageVisibleOffset = 0;
  bool currentPageVisibleOffsetSet = false;
  bool insideBody = false;
  bool htmlEnded_ = false;
  bool syntheticCharacterData = false;
  uint16_t nonVisibleTextDepth = 0;

  // Footnote link tracking
  bool insideFootnoteLink = false;
  int footnoteLinkDepth = -1;
  uint8_t currentFootnoteLinkId = 0;
  FootnoteEntry currentFootnote = {};
  int currentFootnoteLinkTextLen = 0;
  std::vector<std::pair<int, FootnoteEntry>> pendingFootnotes;  // <wordIndex, entry>
  int wordsExtractedInBlock = 0;
  // Latched when a ParsedText could not be created (OOM). Together with
  // ParsedText::hadDroppedWords() this turns layout OOM into ParseStatus::Error
  // so the section build fails readably instead of emitting pages with holes.
  bool layoutOom = false;

  // Resumable parse state. The one-shot parseAndBuildPages() drives these
  // internally; the incremental section builder drives them across render ticks
  // so a large single chapter can yield between pages instead of blocking the UI
  // until the whole thing is laid out. parseFile_ and the expat parser stay alive
  // for the lifetime of the parse so it can be paused and resumed at buffer
  // boundaries.
  XML_Parser xmlParser_ = nullptr;
  // The first bytes go through here (DOCTYPE fix-up for HTML entities); then expat's own buffer.
  xmlcompat::PrologFeeder prolog_;
  WeReadPrivateCache::Reader parseFile_;
  uint32_t parseStartTime_ = 0;
  // Background steps pause inside a buffer: after a block is laid out or an image probed, the
  // parser asks yieldCheck_ and on true suspends expat there; the next parseStep() resumes it.
  std::function<bool()> yieldCheck_;
  uint32_t layoutWork_ = 0;      // makePages() and image probes so far
  uint32_t layoutWorkSeen_ = 0;  // layoutWork_ when yieldCheck_ was last asked
  bool stopRequested_ = false;   // XML_StopParser() called during the current parse call
  bool suspended_ = false;       // expat holds the rest of a buffer; parseStep() resumes it
  bool finalFed_ = false;        // the file's last bytes have been handed to expat
  void yieldPoint();
  static void XMLCALL onStartElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL onEndElement(void* userData, const XML_Char* name);
  static void XMLCALL onCharacterData(void* userData, const XML_Char* s, int len);

  void updateEffectiveInlineStyle();
  // Nothing of the current paragraph is laid down yet (no word, no buffered fragment).
  bool atParagraphStart() const {
    return currentTextBlock && currentTextBlock->isEmpty() && partWordBufferIndex == 0 && !inRuby &&
           !collectingRubyText && leadIndentDropped <= 16 && preDepth_ < 0;
  }
  void startNewTextBlock(const BlockStyle& blockStyle);
  // Ends the current <pre> line: lays it out without the paragraph gap and starts the next.
  void preLineBreak();
  // The space below a finished block: its bottom padding, then the larger of its bottom margin and
  // the 段间距, remembered so the next block's top margin collapses into it.
  void addBlockGap(const BlockStyle& blockStyle);
  void flushPendingAnchor();
  void flushPartWordBuffer();
  // Flushes a pending word fragment before an inline style boundary; the next
  // fragment continues the same visual word (no whitespace separated them).
  void flushPartWordBufferContinuing();
  void fallbackTableRowToStacked();
  void closeTableCell();
  void finishTableRow();
  void addTableRowSeparator();
  void setCurrentPageVisibleOffset(uint32_t offset);
  void makePages(bool includeLastLine = true);
  static EpdFontFamily::Style fontStyleForTextDecoration(CssTextDecoration decoration);
  static void applyDirectionToEntry(StyleStackEntry& entry, const CssStyle& css);
  static void applyFontWeightToEntry(StyleStackEntry& entry, const CssStyle& css);
  static void applyFontStyleToEntry(StyleStackEntry& entry, const CssStyle& css);
  static void applyTextDecorationToEntry(StyleStackEntry& entry, const CssStyle& css);
  static void applyVerticalAlignToEntry(StyleStackEntry& entry, const CssStyle& css);
  void pushTableTextStyleEntry(const CssStyle& cssStyle);
  void pushDecorationStyleEntry(CssTextDecoration defaultDecoration, const CssStyle& cssStyle);
  void emitHorizontalRule(const BlockStyle& blockStyle);
  // startElement() helpers. Each returns true when it fully handled the element
  // (startElement returns), false to continue with the generic tag dispatch.
  // Table structure and content inside an open table (ChapterHtmlSlimParserTable.cpp).
  bool handleTableElement(const XML_Char* name, const XML_Char** atts, const CssStyle& cssStyle);
  // <img>/<image> outside table cells (ChapterHtmlSlimParserImages.cpp).
  bool handleImageElement(const XML_Char** atts, const CssStyle& cssStyle, const BlockStyle& centeredBlockStyle);
  // XML callbacks
  static void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL characterData(void* userData, const XML_Char* s, int len);
  static void XMLCALL defaultHandlerExpand(void* userData, const XML_Char* s, int len);
  static void XMLCALL endElement(void* userData, const XML_Char* name);

 public:
  explicit ChapterHtmlSlimParser(
      std::shared_ptr<Epub> epub, const std::string& filepath, GfxRenderer& renderer, const int fontId,
      const float lineCompression, const uint8_t paragraphSpacing, const uint8_t paragraphAlignment,
      const uint16_t viewportWidth, const uint16_t viewportHeight, const bool focusReadingEnabled,
      const std::function<void(std::unique_ptr<Page>, uint16_t, uint16_t, uint32_t)>& completePageFn,
      const bool embeddedStyle, const std::string& contentBase, const std::string& imageBasePath,
      const uint8_t imageRendering = 0, std::vector<std::string> tocAnchors = {},
      const std::function<void()>& popupFn = nullptr, const CssParser* cssParser = nullptr)

      : epub(epub),
        filepath(filepath),
        renderer(renderer),
        fontId(fontId),
        lineCompression(lineCompression),
        paragraphSpacing(paragraphSpacing),
        paragraphAlignment(paragraphAlignment),
        viewportWidth(viewportWidth),
        viewportHeight(viewportHeight),
        focusReadingEnabled(focusReadingEnabled),
        completePageFn(completePageFn),
        popupFn(popupFn),
        cssParser(cssParser),
        embeddedStyle(embeddedStyle),
        imageRendering(imageRendering),
        contentBase(contentBase),
        imageBasePath(imageBasePath),
        tocAnchors(std::move(tocAnchors)) {}

  ~ChapterHtmlSlimParser();
  void setTextSpacing(const int8_t character, const uint8_t wordPercent) {
    characterSpacing = character;
    wordSpacingPercent = wordPercent;
  }
  void setParagraphIndentSpaces(const uint8_t spaces) { paragraphIndentSpaces = spaces; }
  // The file's contents anchors below its top level: always recorded, no page break (the constructor's
  // tocAnchors are the ones that start a page).
  void setOtherTocAnchors(std::vector<std::string> anchors) { keptAnchors_ = std::move(anchors); }
  // Asked inside parseStep() after each laid-out block or image; true ends the step there (it
  // returns More and the next step carries on from the same byte). nullptr: whole buffers.
  void setYieldCheck(std::function<bool()> check) {
    yieldCheck_ = std::move(check);
    layoutWorkSeen_ = layoutWork_;
  }

  // One-shot parse: builds every page before returning (begin + step* + finish).
  bool parseAndBuildPages();

  // Resumable parse, for the incremental section builder. Drive as:
  //   if (!beginParse()) fail;
  //   loop: switch (parseStep()) { More: keep going / yield; Done: finishParse(); Error: abortParse(); }
  // Pages are emitted via completePageFn as they complete during parseStep(), so
  // the caller can stop once enough pages are built and resume on a later tick.
  enum class ParseStatus { More, Done, Error };
  bool beginParse();
  ParseStatus parseStep();
  bool finishParse();  // flush the trailing page and tear down; returns true
  void abortParse();   // tear down without flushing (error / abandon)

  void addLineToPage(std::unique_ptr<TextBlock> line, uint32_t visibleOffset);
  const std::vector<std::pair<std::string, uint16_t>>& getAnchors() const { return anchorData; }

  // Byte progress of the in-flight parse, used to estimate a still-building section's total page
  // count (a giant single-spine book never fully lays out, so its real count is unknown). Valid
  // between beginParse() and finishParse()/abortParse().
  size_t parseBytesConsumed() { return parseFile_ ? parseFile_.position() : 0; }
  size_t parseTotalBytes() { return parseFile_ ? parseFile_.size() : 0; }
  // The byte the parse has reached: inside a callback, the start of the markup or text it reports
  // (file reads run up to a buffer ahead of it). Places pages by byte for percent jumps.
  size_t parseBytePosition() {
    const XML_Index at = xmlParser_ ? XML_GetCurrentByteIndex(xmlParser_) : -1;
    if (at < 0) return parseBytesConsumed();
    return std::min(static_cast<size_t>(at), parseTotalBytes());
  }
};
