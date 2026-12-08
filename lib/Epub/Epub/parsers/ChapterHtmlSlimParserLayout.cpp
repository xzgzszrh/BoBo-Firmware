// Page assembly for the chapter parser: line placement, paragraph spacing,
// horizontal rules, and the resumable parse lifecycle (begin / step / finish).
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <XmlParserUtils.h>
#include <expat.h>

#include <algorithm>
#include <new>

#include "ChapterHtmlSlimParser.h"
#include "Epub/Page.h"
#include "Epub/ReaderRenderSpec.h"
#include <bobo/time.h>
namespace {
// Minimum file size (in bytes) to show indexing popup - smaller chapters don't benefit from it
constexpr size_t MIN_SIZE_FOR_POPUP = 10 * 1024;  // 10KB
constexpr size_t PARSE_BUFFER_SIZE = 1024;
}  // namespace

void ChapterHtmlSlimParser::emitHorizontalRule(const BlockStyle& blockStyle) {
  if (partWordBufferIndex > 0) {
    flushPartWordBuffer();
  }

  if (currentTextBlock) {
    const BlockStyle parentBlockStyle = currentTextBlock->getBlockStyle();
    startNewTextBlock(parentBlockStyle);
  }

  if (!currentPage) {
    currentPage.reset(new (std::nothrow) Page());
    if (!currentPage) {
      LOG_ERR("EHP", "Failed to create page for horizontal rule");
      return;
    }
    currentPageNextY = 0;
  }

  const int16_t lineHeight = static_cast<int16_t>(renderer.getLineHeight(fontId, lineCompression));
  const int16_t defaultVerticalSpacing = static_cast<int16_t>(lineHeight / 2);
  const int16_t topSpacing =
      static_cast<int16_t>((blockStyle.marginTop > 0 ? blockStyle.marginTop : defaultVerticalSpacing) +
                           (blockStyle.paddingTop > 0 ? blockStyle.paddingTop : 0));
  const int16_t bottomSpacing =
      static_cast<int16_t>((blockStyle.marginBottom > 0 ? blockStyle.marginBottom : defaultVerticalSpacing) +
                           (blockStyle.paddingBottom > 0 ? blockStyle.paddingBottom : 0));
  constexpr uint8_t ruleThickness = 2;
  const int16_t availableWidth =
      std::max<int16_t>(1, static_cast<int16_t>(viewportWidth - blockStyle.totalHorizontalInset()));
  const int16_t width = std::max<int16_t>(1, static_cast<int16_t>(availableWidth / 4));
  const int16_t xPos = static_cast<int16_t>(blockStyle.leftInset() + ((availableWidth - width) / 2));
  const int16_t totalHeight = static_cast<int16_t>(topSpacing + ruleThickness + bottomSpacing);

  if (!currentPage->elements.empty() && currentPageNextY + totalHeight > viewportHeight) {
    setCurrentPageVisibleOffset(visibleTextOffset);
    completePageFn(std::move(currentPage), xpathParagraphIndex, xpathListItemIndex, currentPageVisibleOffset);
    completedPageCount++;
    currentPage.reset(new (std::nothrow) Page());
    if (!currentPage) {
      LOG_ERR("EHP", "Failed to create page after horizontal-rule page break");
      return;
    }
    currentPageNextY = 0;
    currentPageVisibleOffsetSet = false;
  }

  currentPageNextY += topSpacing;

  auto pageRule = makeUniqueNoThrow<PageHorizontalRule>(width, ruleThickness, xPos, currentPageNextY);
  if (!pageRule) {
    LOG_ERR("EHP", "Failed to create PageHorizontalRule");
    return;
  }
  currentPage->elements.push_back(std::move(pageRule));
  setCurrentPageVisibleOffset(visibleTextOffset);
  currentPageNextY = static_cast<int16_t>(currentPageNextY + ruleThickness + bottomSpacing);

  // An id on the rule, or one waiting for the first line of the (empty) block before it: the rule's page.
  flushPendingAnchor();
  placeAnchorsHere();
}

void ChapterHtmlSlimParser::placeAnchorsHere() {
  for (auto& [index, id] : pendingWordAnchors) {
    anchorData.emplace_back(std::move(id), static_cast<uint16_t>(completedPageCount));
  }
  pendingWordAnchors.clear();
}

void ChapterHtmlSlimParser::breakPageBefore() {
  if (!currentPage || currentPage->elements.empty()) return;
  completePageFn(std::move(currentPage), xpathParagraphIndex, xpathListItemIndex, currentPageVisibleOffset);
  completedPageCount++;
  currentPage.reset(new Page());
  currentPageNextY = 0;
  currentPageVisibleOffsetSet = false;
}

ChapterHtmlSlimParser::~ChapterHtmlSlimParser() { abortParse(); }

bool ChapterHtmlSlimParser::beginParse() {
  htmlEnded_ = false;
  // Looked up for every id (binary search): a single-file book can have thousands of entries.
  std::sort(tocAnchors.begin(), tocAnchors.end());
  std::sort(keptAnchors_.begin(), keptAnchors_.end());
  pendingWordAnchors.clear();
  breakBeforeBlock_ = headingBlock_ = brContinuation_ = footnoteLinkHasImage_ = false;
  // Initialize block style stack with a root entry representing "no ancestor block elements".
  // The user's paragraph alignment is set as the default so child elements without explicit
  // text-align inherit it correctly through getCombinedBlockStyle.
  BlockStyle rootBlockStyle;
  rootBlockStyle.alignment = (this->paragraphAlignment == static_cast<uint8_t>(CssTextAlign::None))
                                 ? CssTextAlign::Justify
                                 : static_cast<CssTextAlign>(this->paragraphAlignment);
  blockStyleStack.clear();
  blockStyleStack.reserve(8);
  blockStyleStack.push_back(rootBlockStyle);

  listStack.clear();
  listStack.reserve(4);
  tableDepth = 0;
  insideTableCell = false;
  tableRowStacked = false;
  tableRowsSpannedRemaining = 0;
  tableCellTextBytes = 0;
  tableRowCells.clear();
  for (auto& lines : tableCellLines) {
    lines.clear();
  }
  tableLineVisibleOffsets.clear();

  auto paragraphAlignmentBlockStyle = BlockStyle();
  paragraphAlignmentBlockStyle.textAlignDefined = true;
  const auto align = rootBlockStyle.alignment;
  paragraphAlignmentBlockStyle.alignment = align;
  startNewTextBlock(paragraphAlignmentBlockStyle);

  xmlParser_ = XML_ParserCreate(nullptr);
  if (!xmlParser_) {
    LOG_ERR("EHP", "Couldn't allocate memory for parser");
    return false;
  }

  // Handle HTML entities (like &nbsp;) that aren't in XML spec or DTD
  // Using DefaultHandlerExpand preserves normal entity expansion from DOCTYPE. Expat reports an
  // undeclared entity there only when the DOCTYPE names an external DTD: prolog_ makes sure it does.
  XML_SetDefaultHandlerExpand(xmlParser_, defaultHandlerExpand);
  xmlcompat::setUnknownEncodings(xmlParser_);  // GBK / GB2312 chapters
  prolog_ = xmlcompat::PrologFeeder();

  if (!parseFile_.open(filepath)) {
    destroyXmlParser(xmlParser_);
    xmlParser_ = nullptr;
    return false;
  }

  // Get file size to decide whether to show indexing popup.
  if (popupFn && parseFile_.size() >= MIN_SIZE_FOR_POPUP) {
    popupFn();
  }

  XML_SetUserData(xmlParser_, this);
  XML_SetElementHandler(xmlParser_, onStartElement, onEndElement);
  XML_SetCharacterDataHandler(xmlParser_, onCharacterData);
  suspended_ = false;
  finalFed_ = false;

  parseStartTime_ = bobo::time::millis();
  return true;
}

// The registered callbacks: the handler, then a chance to pause there.
void XMLCALL ChapterHtmlSlimParser::onStartElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  startElement(userData, name, atts);
  static_cast<ChapterHtmlSlimParser*>(userData)->yieldPoint();
}

void XMLCALL ChapterHtmlSlimParser::onEndElement(void* userData, const XML_Char* name) {
  endElement(userData, name);
  static_cast<ChapterHtmlSlimParser*>(userData)->yieldPoint();
}

void XMLCALL ChapterHtmlSlimParser::onCharacterData(void* userData, const XML_Char* s, const int len) {
  characterData(userData, s, len);
  static_cast<ChapterHtmlSlimParser*>(userData)->yieldPoint();
}

// One parse step used to run a whole 1 KB buffer: several paragraphs laid out (each new glyph's
// metrics read from the SD font) and images probed, 100-800 ms in which keys went unread. Asked only
// after such work, so the check (a clock read and the key lines) stays off the plain text path.
void ChapterHtmlSlimParser::yieldPoint() {
  if (!yieldCheck_ || stopRequested_ || layoutWork_ == layoutWorkSeen_ || !xmlParser_) return;
  layoutWorkSeen_ = layoutWork_;
  if (!yieldCheck_()) return;
  if (XML_StopParser(xmlParser_, XML_TRUE) == XML_STATUS_OK) stopRequested_ = true;
}

ChapterHtmlSlimParser::ParseStatus ChapterHtmlSlimParser::parseStep() {
  // Layout OOM latched during the previous buffer's callbacks: fail the build
  // instead of emitting pages with silently missing text.
  if (layoutOom || (currentTextBlock && currentTextBlock->hadDroppedWords())) {
    LOG_ERR("EHP", "Text layout dropped content (OOM); failing section build");
    return ParseStatus::Error;
  }

  const auto statusAfter = [this](const enum XML_Status status, const bool final) {
    if (status == XML_STATUS_ERROR) {
      if (htmlEnded_) {
        LOG_DBG("EHP", "Ignoring trailing data after </html>: %s", XML_ErrorString(XML_GetErrorCode(xmlParser_)));
        return ParseStatus::Done;
      }
      LOG_ERR("EHP", "Parse error at line %lu:\n%s", XML_GetCurrentLineNumber(xmlParser_),
              XML_ErrorString(XML_GetErrorCode(xmlParser_)));
      return ParseStatus::Error;
    }
    if (status == XML_STATUS_SUSPENDED) {
      suspended_ = true;  // expat keeps the unparsed rest of the buffer
      return ParseStatus::More;
    }
    return final ? ParseStatus::Done : ParseStatus::More;
  };

  stopRequested_ = false;
  if (suspended_) {
    // The previous step paused inside a buffer: finish what expat already holds before reading on.
    suspended_ = false;
    return statusAfter(XML_ResumeParser(xmlParser_), finalFed_);
  }

  void* const buf = XML_GetBuffer(xmlParser_, PARSE_BUFFER_SIZE);
  if (!buf) {
    LOG_ERR("EHP", "Couldn't allocate memory for buffer");
    return ParseStatus::Error;
  }

  const int got = parseFile_.read(buf, PARSE_BUFFER_SIZE);
  if (got < 0) return ParseStatus::Error;
  const size_t len = static_cast<size_t>(got);

  if (len == 0 && parseFile_.available() > 0) {
    LOG_ERR("EHP", "File read error");
    return ParseStatus::Error;
  }

  const int done = parseFile_.available() == 0;
  finalFed_ = done != 0;

  // Until the root element shows, the bytes go through the prolog fix-up (copied out of expat's
  // buffer; the reserved space is simply not committed), then straight from expat's buffer.
  const enum XML_Status status = prolog_.passthrough()
                                     ? XML_ParseBuffer(xmlParser_, static_cast<int>(len), done)
                                     : prolog_.feed(xmlParser_, static_cast<const char*>(buf), len, done != 0);
  return statusAfter(status, finalFed_);
}

void ChapterHtmlSlimParser::abortParse() {
  if (xmlParser_) {
    destroyXmlParser(xmlParser_);
    xmlParser_ = nullptr;
  }
  // Only close the file if it was successfully opened in beginParse()
  if (parseFile_.isOpen()) {
    parseFile_.close();
  }
}

bool ChapterHtmlSlimParser::finishParse() {
  // Same check as parseStep(): drops in the final buffer would otherwise slip
  // through because Done is returned before the next step's check runs.
  if (layoutOom || (currentTextBlock && currentTextBlock->hadDroppedWords())) {
    LOG_ERR("EHP", "Text layout dropped content (OOM); failing section build");
    return false;
  }

  if (xmlParser_) {
    LOG_DBG("EHP", "Time to parse and build pages: %lu ms", bobo::time::millis() - parseStartTime_);
    destroyXmlParser(xmlParser_);
    xmlParser_ = nullptr;
  }
  parseFile_.close();

  // Process last page if there is still text
  if (currentTextBlock) {
    makePages();
    // Re-check: makePages() latches layoutOom for lines dropped DURING this
    // final layout, which the entry check above cannot have seen.
    if (layoutOom) {
      LOG_ERR("EHP", "Text layout dropped content (OOM); failing section build");
      return false;
    }
    flushPendingAnchor();
    placeAnchorsHere();
    setCurrentPageVisibleOffset(visibleTextOffset);
    completePageFn(std::move(currentPage), xpathParagraphIndex, xpathListItemIndex, currentPageVisibleOffset);
    completedPageCount++;
    currentPage.reset();
    currentTextBlock.reset();
  }

  return true;
}

bool ChapterHtmlSlimParser::parseAndBuildPages() {
  if (!beginParse()) {
    return false;
  }
  for (;;) {
    const ParseStatus status = parseStep();
    if (status == ParseStatus::Error) {
      abortParse();
      return false;
    }
    if (status == ParseStatus::Done) {
      break;
    }
  }
  return finishParse();
}

void ChapterHtmlSlimParser::addLineToPage(std::unique_ptr<TextBlock> line, const uint32_t visibleOffset) {
  const int baseLineHeight = renderer.getLineHeight(fontId, lineCompression);
  const int rubyShift = line->getRubyShift(renderer.getFontAscenderSize(fontId));
  const int lineHeight = baseLineHeight + rubyShift;

  if (!currentPage) {
    currentPage.reset(new Page());
    currentPageNextY = 0;
    currentPageVisibleOffsetSet = false;
  }

  if (currentPageNextY + lineHeight > viewportHeight) {
    setCurrentPageVisibleOffset(visibleOffset);
    completePageFn(std::move(currentPage), xpathParagraphIndex, xpathListItemIndex, currentPageVisibleOffset);
    completedPageCount++;
    currentPage.reset(new Page());
    currentPageNextY = 0;
    currentPageVisibleOffsetSet = false;
  }
  setCurrentPageVisibleOffset(visibleOffset);

  // Track cumulative words to assign footnotes to the page containing their anchor
  wordsExtractedInBlock += line->wordCount();
  // Ids whose next word is on this line: this page (a note's back-link target in a long paragraph
  // used to get the page where the paragraph ended).
  size_t placedAnchors = 0;
  while (placedAnchors < pendingWordAnchors.size() && pendingWordAnchors[placedAnchors].first < wordsExtractedInBlock) {
    anchorData.emplace_back(std::move(pendingWordAnchors[placedAnchors].second), static_cast<uint16_t>(completedPageCount));
    ++placedAnchors;
  }
  pendingWordAnchors.erase(pendingWordAnchors.begin(), pendingWordAnchors.begin() + placedAnchors);
  auto footnoteIt = pendingFootnotes.begin();
  while (footnoteIt != pendingFootnotes.end() && footnoteIt->first <= wordsExtractedInBlock) {
    currentPage->addFootnote(footnoteIt->second.number, footnoteIt->second.href);
    ++footnoteIt;
  }
  pendingFootnotes.erase(pendingFootnotes.begin(), footnoteIt);

  // Apply horizontal left inset (margin + padding) as x position offset
  const int16_t xOffset = line->getBlockStyle().leftInset();
  for (const auto& link : line->takeLinkSpans()) {
    if (!currentPage->addLink(link.href, static_cast<int16_t>(xOffset + link.x),
                              static_cast<int16_t>(currentPageNextY + rubyShift - link.topLift), link.width,
                              static_cast<int16_t>(baseLineHeight + link.topLift))) {
      LOG_DBG("EHP", "Dropped page link: %.48s", link.href);
    }
  }
  auto pageLine = makeUniqueNoThrow<PageLine>(std::move(line), xOffset, currentPageNextY);
  if (!pageLine) {
    LOG_ERR("EHP", "OOM: PageLine");
    return;
  }
  currentPage->elements.push_back(std::move(pageLine));
  currentPageNextY += lineHeight;
}

// includeLastLine=false is a soft flush of a long block (upstream d5693c32, #3875): its top spacing
// applies before the block's first extracted line only, its bottom spacing and leftover footnotes only
// when the block is finalized.
void ChapterHtmlSlimParser::makePages(const bool includeLastLine) {
  if (!currentTextBlock) {
    LOG_ERR("EHP", "!! No text block to make pages for !!");
    return;
  }
  ++layoutWork_;

  // Latch before layout: startNewTextBlock() replaces the block right after
  // this returns, which would otherwise lose its dropped-words flag before
  // parseStep()/finishParse() get to check it.
  if (currentTextBlock->hadDroppedWords()) {
    layoutOom = true;
  }

  if (!currentPage) {
    currentPage.reset(new Page());
    currentPageNextY = 0;
    currentPageVisibleOffsetSet = false;
  }

  const BlockStyle& blockStyle = currentTextBlock->getBlockStyle();

  // Calculate effective width accounting for horizontal margins/padding
  const int horizontalInset = blockStyle.totalHorizontalInset();
  const uint16_t effectiveWidth =
      (horizontalInset < viewportWidth) ? static_cast<uint16_t>(viewportWidth - horizontalInset) : viewportWidth;

  currentTextBlock->layoutAndExtractLines(
      renderer, fontId, effectiveWidth,
      [this](std::unique_ptr<TextBlock> textBlock, const uint32_t offset) {
        // Top spacing before the paragraph (stored in pixels), on the block's first line only. The top
        // margin collapses with the gap the previous block left (browser margin collapsing): only the
        // part of it that exceeds that gap is added.
        if (wordsExtractedInBlock == 0) {
          const auto& style = currentTextBlock->getBlockStyle();
          int16_t top = style.marginTop > 0 ? style.marginTop : 0;
          if (currentPage && trailingGapPage_ == completedPageCount && trailingGapEndY_ == currentPageNextY) {
            top = static_cast<int16_t>(std::max(0, top - trailingGap_));
          }
          // A contents entry starts on a new page, its heading with it. A heading keeps the line after
          // it company: with no room for both, it goes to the next page.
          const int lineHeight = renderer.getLineHeight(fontId, lineCompression);
          if (breakBeforeBlock_ ||
              (headingBlock_ && currentPageNextY + top + style.paddingTop + 2 * lineHeight > viewportHeight)) {
            breakPageBefore();
            if (currentPageNextY == 0) top = style.marginTop > 0 ? style.marginTop : 0;
          }
          breakBeforeBlock_ = false;
          currentPageNextY += top;
          if (style.paddingTop > 0) {
            currentPageNextY += style.paddingTop;
          }
        }
        addLineToPage(std::move(textBlock), offset);
      },
      includeLastLine, characterSpacing, wordSpacingPercent);

  // Latch again after layout: extractLine can drop a whole line (TextBlock
  // arena OOM) during the call above, after the pre-layout latch ran, and the
  // block is replaced right after this returns.
  if (currentTextBlock->hadDroppedWords()) {
    layoutOom = true;
  }

  // A soft flush keeps the block open: trailing spacing and footnotes wait for the final flush.
  if (!includeLastLine) {
    return;
  }

  // Fallback: transfer any remaining pending footnotes to current page.
  // Normally addLineToPage handles this via word-index tracking, but this catches
  // edge cases where a footnote's word index equals the exact block size.
  if (!pendingFootnotes.empty() && currentPage) {
    for (const auto& [idx, fn] : pendingFootnotes) {
      currentPage->addFootnote(fn.number, fn.href);
    }
    pendingFootnotes.clear();
  }
  // Ids after the block's last word.
  placeAnchorsHere();

  // A <pre> line: the next line follows directly.
  if (suppressBlockGap_) {
    return;
  }
  addBlockGap(blockStyle);
}

void ChapterHtmlSlimParser::addBlockGap(const BlockStyle& blockStyle) {
  // Bottom spacing after the paragraph (stored in pixels): its padding, then one gap that is the larger
  // of the book's bottom margin and the reader's 段间距 (quarter lines). The two collapse rather than
  // add, so the setting can also make a book's spacing smaller; the next block's top margin collapses
  // into the same gap (see the line callback in makePages()).
  if (blockStyle.paddingBottom > 0) {
    currentPageNextY += blockStyle.paddingBottom;
  }
  const int lineHeight = renderer.getLineHeight(fontId, lineCompression);
  const int16_t gap = std::max<int16_t>(blockStyle.marginBottom > 0 ? blockStyle.marginBottom : 0,
                                        paragraphGapPx(lineHeight, paragraphSpacing));
  currentPageNextY += gap;
  trailingGap_ = gap;
  trailingGapEndY_ = currentPageNextY;
  trailingGapPage_ = completedPageCount;
}

void ChapterHtmlSlimParser::preLineBreak() {
  if (partWordBufferIndex > 0) {
    flushPartWordBuffer();
  }
  nextWordContinues = false;
  if (preSkipNewline_) {
    preSkipNewline_ = false;
    preLineStart_ = true;
    return;
  }
  if (!currentTextBlock) {
    return;
  }
  if (currentTextBlock->isEmpty()) {
    // An empty line keeps its height: it holds one no-break space.
    partWordBuffer[0] = ' ';
    partWordBufferIndex = 1;
    partWordVisibleOffset = visibleTextOffset;
    flushPartWordBuffer();
  }
  const BlockStyle lineStyle = currentTextBlock->getBlockStyle().withoutTop();
  suppressBlockGap_ = true;
  makePages();
  suppressBlockGap_ = false;
  currentTextBlock = makeUniqueNoThrow<ParsedText>(focusReadingEnabled, lineStyle, 0);
  if (!currentTextBlock) {
    LOG_ERR("EHP", "OOM: ParsedText for a <pre> line");
    layoutOom = true;
  }
  wordsExtractedInBlock = 0;
  preLineStart_ = true;
}
