#include "TextBlock.h"

#include <BidiUtils.h>
#include <GfxRenderer.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <Memory.h>
#include <MemoryManager.h>
#include <Serialization.h>

#include <algorithm>
#include <cstring>

size_t TextBlock::arenaSize(const uint16_t wordCount, const bool hasFocus, const uint16_t textBytes) {
  // Layout documented in TextBlock.h: 16-bit arrays first, then 8-bit arrays, then text.
  size_t size = static_cast<size_t>(wordCount) * (sizeof(uint16_t) + sizeof(int16_t) + sizeof(uint8_t));
  if (hasFocus) {
    size += static_cast<size_t>(wordCount) * (sizeof(uint16_t) + sizeof(uint8_t));
  }
  return size + textBytes;
}

void TextBlock::bindArenaPointers() {
  uint8_t* base = arena.get();
  const size_t wc = numWords;
  textOffArr = reinterpret_cast<const uint16_t*>(base);
  xposArr = reinterpret_cast<const int16_t*>(base + wc * 2);
  size_t off = wc * 4;
  if (focusPresent) {
    focusSuffixXArr = reinterpret_cast<const uint16_t*>(base + off);
    off += wc * 2;
  }
  stylesArr = base + off;
  off += wc;
  if (focusPresent) {
    focusBoundaryArr = base + off;
    off += wc;
  }
  textArr = reinterpret_cast<const char*>(base + off);
}

TextBlock::TextBlock(const std::vector<std::string>& words, const std::vector<int16_t>& wordXpos,
                     const std::vector<EpdFontFamily::Style>& wordStyles, const std::vector<uint8_t>& focusBoundary,
                     const std::vector<uint16_t>& focusSuffixX, const BlockStyle& blockStyle,
                     std::vector<std::string> rubyTexts, std::vector<LinkSpan> linkSpans)
    : blockStyle(blockStyle), rubyTexts(std::move(rubyTexts)), linkSpans(std::move(linkSpans)) {
  // Same invariant as deserialize(): a block never holds an all-empty rubyTexts, so a
  // ruby-less line costs nothing beyond its arena. The layout engine hands one over for
  // every line it extracts, ruby or not; release it here rather than carrying it for the
  // block's lifetime. Move-assigning an empty vector frees the buffer (clear() would not).
  if (!hasRuby()) {
    this->rubyTexts = std::vector<std::string>{};
  }

  // Focus annotations are optional: empty vectors mean no word in this block has a split.
  // When present, they must be sized in lockstep with words[].
  const bool hasFocus = !focusBoundary.empty();
  if (words.size() != wordXpos.size() || words.size() != wordStyles.size() || words.size() > 10000 ||
      (hasFocus && (words.size() != focusBoundary.size() || words.size() != focusSuffixX.size()))) {
    LOG_ERR("TXB", "Construction failed: size mismatch (words=%u, xpos=%u, styles=%u, boundary=%u, suffixX=%u)",
            static_cast<uint32_t>(words.size()), static_cast<uint32_t>(wordXpos.size()),
            static_cast<uint32_t>(wordStyles.size()), static_cast<uint32_t>(focusBoundary.size()),
            static_cast<uint32_t>(focusSuffixX.size()));
    isValid = false;
    return;
  }

  numWords = static_cast<uint16_t>(words.size());
  focusPresent = hasFocus;
  if (numWords == 0) {
    return;  // valid empty block, no arena
  }

  // Pass 1: total text size, one NUL per word. A line is at most a physical
  // row of the page, so uint16_t offsets are ample; reject anything larger.
  size_t totalText = 0;
  for (const auto& w : words) totalText += w.size() + 1;
  if (totalText > UINT16_MAX) {
    LOG_ERR("TXB", "Construction failed: text size %u exceeds arena limit", static_cast<uint32_t>(totalText));
    numWords = 0;
    focusPresent = false;
    isValid = false;
    return;
  }
  textBytes = static_cast<uint16_t>(totalText);

  const size_t size = arenaSize(numWords, focusPresent, textBytes);
  arena = makeUniqueNoThrow<uint8_t[]>(size);
  if (!arena) {
    // Evict rebuildable caches (SD-font mini data, render glyph cache) and
    // retry once before declaring the line lost.
    freeink::MemoryManager::instance().ensureFree(size + 4 * 1024);
    arena = makeUniqueNoThrow<uint8_t[]>(size);
  }
  if (!arena) {
    LOG_ERR("TXB", "OOM: arena %u bytes", static_cast<uint32_t>(size));
    numWords = 0;
    textBytes = 0;
    focusPresent = false;
    isValid = false;
    return;
  }
  bindArenaPointers();

  // Pass 2: fill. Mutable aliases of the const views bound above.
  auto* textOff = const_cast<uint16_t*>(textOffArr);
  auto* xpos = const_cast<int16_t*>(xposArr);
  auto* styles = const_cast<uint8_t*>(stylesArr);
  auto* text = const_cast<char*>(textArr);
  uint16_t off = 0;
  for (uint16_t i = 0; i < numWords; i++) {
    textOff[i] = off;
    xpos[i] = wordXpos[i];
    styles[i] = static_cast<uint8_t>(wordStyles[i]);
    memcpy(text + off, words[i].data(), words[i].size());
    off += static_cast<uint16_t>(words[i].size());
    text[off++] = '\0';
  }
  if (focusPresent) {
    auto* suffixX = const_cast<uint16_t*>(focusSuffixXArr);
    auto* boundary = const_cast<uint8_t*>(focusBoundaryArr);
    for (uint16_t i = 0; i < numWords; i++) {
      suffixX[i] = focusSuffixX[i];
      boundary[i] = focusBoundary[i];
    }
  }
}

bool TextBlock::hasRuby() const {
  for (const auto& rt : rubyTexts) {
    if (!rt.empty()) return true;
  }
  return false;
}

void TextBlock::renderRule(const GfxRenderer& renderer, const int fontId, const int x, const int y) const {
  if (!isValid || numWords == 0 || renderer.isFontCacheScanning()) {
    return;
  }
  int left = 0;
  int right = -1;  // the word that ends furthest right (words may be in visual RTL order)
  for (uint16_t i = 0; i < numWords; i++) {
    const char* word = wordText(i);
    if (word[0] == ' ' && word[1] == '\0') continue;  // a no-break space token
    if (right < 0 || xposArr[i] < xposArr[left]) left = i;
    if (right < 0 || xposArr[i] > xposArr[right]) right = i;
  }
  if (right < 0) {
    return;
  }
  const int8_t tracking = blockStyle.characterSpacing;
  const int startX = x + xposArr[left];
  const int endX = x + xposArr[right] +
                   renderer.getTextAdvanceX(fontId, wordText(right), wordStyle(right), tracking,
                                            BidiUtils::BidiBaseDir::AUTO, GfxRenderer::TextMeasureMode::Rendered) -
                   1;
  // Below the baseline by a third of the font's natural descent: under the glyphs at every line
  // spacing (TIGHT takes 5 % off the advance, not off the font), and clear of the next line.
  const int ascender = renderer.getFontAscenderSize(fontId);
  const int descent = renderer.getLineHeight(fontId) - ascender;
  const int ruleY = y + getRubyShift(ascender) + ascender + std::max(2, descent / 3);
  if (endX > startX) {
    renderer.drawLine(startX, ruleY, endX, ruleY, 1, true);
  }
}

void TextBlock::render(const GfxRenderer& renderer, const int fontId, const int x, const int y) const {
  if (!isValid) {
    LOG_ERR("TXB", "Render skipped: invalid block");
    return;
  }
  const int8_t tracking = blockStyle.characterSpacing;

  const bool scanning = renderer.isFontCacheScanning();
  const int ascender = renderer.getFontAscenderSize(fontId);

  // Resolve ruby positions. Layout (extractLine) has already reserved extraStartOffset on the
  // left and extraEndOffset on the right, so the centered rubyX is always within the page margins.
  struct RubyDrawInfo {
    int x;
    std::string text;
    BidiUtils::BidiBaseDir baseDir;
  };
  const bool blockHasRuby = hasRuby();
  std::vector<RubyDrawInfo> rubies;
  if (blockHasRuby) {
    rubies.resize(numWords);
    for (uint16_t i = 0; i < numWords; i++) {
      if (i < rubyTexts.size() && !rubyTexts[i].empty() && (wordStyle(i) & EpdFontFamily::RUBY_CONTINUE) == 0) {
        int groupWordCount = 1;
        while (i + groupWordCount < numWords && (wordStyle(i + groupWordCount) & EpdFontFamily::RUBY_CONTINUE) != 0) {
          groupWordCount++;
        }
        int groupActualWidth = 0;
        for (int k = 0; k < groupWordCount; ++k) {
          groupActualWidth += renderer.getTextAdvanceX(fontId, wordText(i + k), wordStyle(i + k), tracking);
        }
        const int rubyWidth = renderer.getTextAdvanceX(fontId, rubyTexts[i].c_str(), EpdFontFamily::SUP, tracking);
        const int leaderWordX = xposArr[i] + x;
        const auto baseDir =
            static_cast<BidiUtils::BidiBaseDir>(BidiUtils::detectParagraphLevel(wordText(i), blockStyle.isRtl ? 1 : 0));
        rubies[i] = {leaderWordX - (rubyWidth - groupActualWidth) / 2, rubyTexts[i], baseDir};
        i += groupWordCount - 1;
      }
    }
  }

  struct DecorationLineTracker {
    EpdFontFamily::Style style;
    int yOffset;
    int startX = -1;
    int endX = -1;
    int yPos = 0;

    bool active() const { return startX != -1; }
    void reset() {
      startX = -1;
      endX = -1;
      yPos = 0;
    }
  };

  DecorationLineTracker decorationLines[] = {
      {EpdFontFamily::UNDERLINE, ascender + 2},
      {EpdFontFamily::STRIKETHROUGH, ascender * 4 / 5},
  };

  const auto flushDecoration = [&](DecorationLineTracker& line) {
    if (line.active()) {
      renderer.drawLine(line.startX, line.yPos, line.endX, line.yPos, 2, true);
      line.reset();
    }
  };
  const auto flushDecorations = [&]() {
    for (auto& line : decorationLines) {
      flushDecoration(line);
    }
  };

  // Loop-invariant: hoisted out of the word loop so rubyTexts is scanned once,
  // not once per word.
  const int rubyShift = getRubyShift(ascender);

  for (uint16_t i = 0; i < numWords; i++) {
    const char* word = wordText(i);
    const int drawX = xposArr[i] + x;
    const EpdFontFamily::Style currentStyle = wordStyle(i);
    const auto baseDir =
        static_cast<BidiUtils::BidiBaseDir>(BidiUtils::detectParagraphLevel(word, blockStyle.isRtl ? 1 : 0));
    const uint8_t boundary = focusBoundary(i);

    // SUP/SUB shift the baseline passed to drawText; the glyph is also scaled 50% inside
    // drawText, so these offsets are chosen relative to the full-size ascender:
    //   SUP: raise by 40% of ascender — sits clearly above the cap-height
    //   SUB: lower by 25% of ascender — descends below baseline without clashing with ascenders below
    int wordY = y + rubyShift;
    if ((currentStyle & EpdFontFamily::SUP) != 0) {
      wordY -= ascender * 2 / 5;
    } else if ((currentStyle & EpdFontFamily::SUB) != 0) {
      wordY += ascender / 4;
    }

    if (boundary > 0) {
      // Focus split: draw bold prefix, then the regular suffix at a pre-computed x offset.
      // The bold prefix is bounded to 9 codepoints by the clamp on targetBoldChars in
      // ParsedText::addWord; 9 UTF-8 codepoints occupy at most 9 * 4 = 36 bytes, +1 for null = 37.
      // suffixX is computed at cache-creation time to avoid font metric lookups at render time.
      static constexpr size_t MAX_FOCUS_PREFIX_BYTES = 9 * 4 + 1;
      char boldBuf[40];
      static_assert(sizeof(boldBuf) >= MAX_FOCUS_PREFIX_BYTES,
                    "boldBuf too small for max focus prefix (9 codepoints * 4 UTF-8 bytes + null)");
      const auto boldStyle = static_cast<EpdFontFamily::Style>(currentStyle | EpdFontFamily::BOLD);
      const size_t boldLen =
          std::min<size_t>({static_cast<size_t>(boundary), static_cast<size_t>(wordTextLen(i)), sizeof(boldBuf) - 1});
      memcpy(boldBuf, word, boldLen);
      boldBuf[boldLen] = '\0';
      renderer.drawText(fontId, drawX, wordY, boldBuf, true, boldStyle, baseDir, tracking);
      const int suffixX = drawX + focusSuffixXArr[i];
      renderer.drawText(fontId, suffixX, wordY, word + boldLen, true, currentStyle, baseDir, tracking);
    } else {
      renderer.drawText(fontId, drawX, wordY, word, true, currentStyle, baseDir, tracking);
    }

    // Horizontal ruby text rendering
    if (blockHasRuby && i < rubyTexts.size() && !rubyTexts[i].empty() &&
        (wordStyle(i) & EpdFontFamily::RUBY_CONTINUE) == 0) {
      const int rubyY = wordY - ascender;
      renderer.drawText(fontId, rubies[i].x, rubyY, rubies[i].text.c_str(), true, EpdFontFamily::SUP, rubies[i].baseDir,
                        tracking);
    }

    if (scanning) {
      continue;
    }

    if (EpdFontFamily::hasTextDecoration(currentStyle)) {
      int lineStartX = drawX;
      int lineWidth = renderer.getTextAdvanceX(fontId, word, currentStyle, tracking, baseDir,
                                               GfxRenderer::TextMeasureMode::Rendered);

      // Do not decorate the synthetic em-space used for paragraph indentation.
      if (wordTextLen(i) >= 3 && static_cast<uint8_t>(word[0]) == 0xE2 && static_cast<uint8_t>(word[1]) == 0x80 &&
          static_cast<uint8_t>(word[2]) == 0x83) {
        const char* visibleText = word + 3;
        lineStartX += renderer.getTextAdvanceX(fontId, "\xe2\x80\x83", currentStyle, tracking, baseDir,
                                               GfxRenderer::TextMeasureMode::Rendered);
        lineWidth = renderer.getTextAdvanceX(fontId, visibleText, currentStyle, tracking, baseDir,
                                             GfxRenderer::TextMeasureMode::Rendered);
      }

      for (auto& line : decorationLines) {
        if ((currentStyle & line.style) == 0) {
          flushDecoration(line);
          continue;
        }

        const int lineY = wordY + line.yOffset;
        if (line.active() && line.yPos != lineY) {
          flushDecoration(line);
        }
        if (!line.active()) {
          line.startX = lineStartX;
          line.yPos = lineY;
        }
        line.endX = lineStartX + lineWidth;
      }
    } else {
      flushDecorations();
    }
  }
  flushDecorations();
}

namespace {
// A record's small fields are packed into one buffer and written / read in one call, byte for byte what the
// field-by-field serialization:: calls wrote (raw values in order): the same file format, a few calls per
// line instead of about forty (each a locked DFS call on SiFli).
template <typename T>
void putPod(uint8_t*& p, const T& v) {
  memcpy(p, &v, sizeof(T));
  p += sizeof(T);
}
template <typename T>
void getPod(const uint8_t*& p, T& v) {
  memcpy(&v, p, sizeof(T));
  p += sizeof(T);
}
constexpr size_t kHeadBytes = sizeof(uint16_t) + sizeof(uint8_t) + sizeof(uint16_t);
constexpr size_t kStyleBytes =
    sizeof(BlockStyle::alignment) + sizeof(BlockStyle::textAlignDefined) + sizeof(BlockStyle::marginTop) +
    sizeof(BlockStyle::marginBottom) + sizeof(BlockStyle::marginLeft) + sizeof(BlockStyle::marginRight) +
    sizeof(BlockStyle::paddingTop) + sizeof(BlockStyle::paddingBottom) + sizeof(BlockStyle::paddingLeft) +
    sizeof(BlockStyle::paddingRight) + sizeof(BlockStyle::textIndent) + sizeof(BlockStyle::textIndentDefined) +
    sizeof(BlockStyle::isRtl) + sizeof(BlockStyle::directionDefined) + sizeof(BlockStyle::characterSpacing);
}  // namespace

bool TextBlock::serialize(bobo::storage::File& file) const {
  if (!isValid) {
    LOG_ERR("TXB", "Serialization failed: invalid block");
    return false;
  }

  // Word data: scalars, then the arena verbatim -- its in-memory layout is
  // exactly the on-disk layout (see TextBlock.h), so one write covers all
  // per-word arrays and the text blob.
  {
    uint8_t head[kHeadBytes];
    uint8_t* p = head;
    putPod(p, numWords);
    putPod(p, static_cast<uint8_t>(focusPresent ? 1 : 0));
    putPod(p, textBytes);
    file.write(head, sizeof(head));
  }
  if (numWords > 0) {
    const size_t size = arenaSize(numWords, focusPresent, textBytes);
    if (file.write(arena.get(), size) != size) {
      LOG_ERR("TXB", "Serialization failed: arena write (%u bytes)", static_cast<uint32_t>(size));
      return false;
    }
  }

  // Ruby text data: (u32 length, bytes) per word, as serialization::writeString writes it, in one write
  // (nearly always all lengths 0). Field by field it was two calls per word, each a locked card call on SiFli.
  {
    std::string ruby(static_cast<size_t>(numWords) * sizeof(uint32_t), '\0');
    if (!rubyTexts.empty()) {
      ruby.clear();
      for (size_t i = 0; i < numWords; i++) {
        const std::string& text = i < rubyTexts.size() ? rubyTexts[i] : std::string();
        const uint32_t len = static_cast<uint32_t>(text.size());
        ruby.append(reinterpret_cast<const char*>(&len), sizeof(len));
        ruby.append(text);
      }
    }
    if (!ruby.empty()) file.write(reinterpret_cast<const uint8_t*>(ruby.data()), ruby.size());
  }

  // Style (alignment + margins/padding/indent), in one write.
  uint8_t style[kStyleBytes];
  uint8_t* p = style;
  putPod(p, blockStyle.alignment);
  putPod(p, blockStyle.textAlignDefined);
  putPod(p, blockStyle.marginTop);
  putPod(p, blockStyle.marginBottom);
  putPod(p, blockStyle.marginLeft);
  putPod(p, blockStyle.marginRight);
  putPod(p, blockStyle.paddingTop);
  putPod(p, blockStyle.paddingBottom);
  putPod(p, blockStyle.paddingLeft);
  putPod(p, blockStyle.paddingRight);
  putPod(p, blockStyle.textIndent);
  putPod(p, blockStyle.textIndentDefined);
  putPod(p, blockStyle.isRtl);
  putPod(p, blockStyle.directionDefined);
  putPod(p, blockStyle.characterSpacing);
  file.write(style, sizeof(style));

  return true;
}

std::unique_ptr<TextBlock> TextBlock::deserialize(bobo::storage::File& file) {
  uint16_t wc = 0;
  uint8_t hasFocus = 0;
  uint16_t textBytes = 0;
  {
    uint8_t head[kHeadBytes] = {};
    if (static_cast<int>(file.read(head, sizeof(head))) != static_cast<int>(sizeof(head))) {
      LOG_ERR("TXB", "Deserialization failed: short header");
      return nullptr;
    }
    const uint8_t* p = head;
    getPod(p, wc);
    getPod(p, hasFocus);
    getPod(p, textBytes);
  }

  // Sanity checks: cap the arena allocation and reject impossible geometry
  // (every word carries at least its NUL terminator).
  if (wc > 10000) {
    LOG_ERR("TXB", "Deserialization failed: word count %u exceeds maximum", wc);
    return nullptr;
  }
  if ((wc == 0 && textBytes != 0) || (wc > 0 && textBytes < wc)) {
    LOG_ERR("TXB", "Deserialization failed: bad text size %u for %u words", textBytes, wc);
    return nullptr;
  }

  std::unique_ptr<TextBlock> block(new (std::nothrow) TextBlock());
  if (!block) {
    LOG_ERR("TXB", "OOM: TextBlock");
    return nullptr;
  }
  block->numWords = wc;
  block->textBytes = textBytes;
  block->focusPresent = hasFocus != 0;

  if (wc > 0) {
    const size_t size = arenaSize(wc, block->focusPresent, textBytes);
    block->arena = makeUniqueNoThrow<uint8_t[]>(size);
    if (!block->arena) {
      LOG_ERR("TXB", "OOM: arena %u bytes", static_cast<uint32_t>(size));
      return nullptr;
    }
    if (file.read(block->arena.get(), size) != size) {
      LOG_ERR("TXB", "Deserialization failed: arena read (%u bytes)", static_cast<uint32_t>(size));
      return nullptr;
    }
    block->bindArenaPointers();

    // Validate offsets before anything dereferences wordText(): offset 0 first,
    // strictly increasing, in bounds, and every word NUL-terminated (word i ends
    // at the byte before offset i+1; the last word at the last text byte).
    const uint16_t* textOff = block->textOffArr;
    const char* text = block->textArr;
    if (textOff[0] != 0 || text[textBytes - 1] != '\0') {
      LOG_ERR("TXB", "Deserialization failed: corrupt text layout");
      return nullptr;
    }
    for (uint16_t i = 1; i < wc; i++) {
      if (textOff[i] <= textOff[i - 1] || textOff[i] >= textBytes || text[textOff[i] - 1] != '\0') {
        LOG_ERR("TXB", "Deserialization failed: corrupt word offset %u", i);
        return nullptr;
      }
    }
  }

  // Ruby text data. Ruby is a CJK feature, so for nearly every book every entry here
  // is the empty string. Materializing the vector regardless costs wordCount * 24 bytes
  // (sizeof(std::string)) plus a heap block per line, held for as long as the page is
  // resident -- several KB of DRAM on a full page, none of it ever read. An empty
  // rubyTexts is already the "no ruby" representation: hasRuby() reports false and every
  // other reader is guarded by `i < rubyTexts.size()`, so allocate lazily and only once a
  // non-empty annotation actually shows up.
  //
  // `scratch` is reused across words: readString() resizes it to the incoming length and
  // overwrites every byte, so a moved-from value carries nothing into the next iteration.
  //
  // The lengths are read as one block of wc u32s first (what the section is when no word has ruby): a
  // field-by-field read was two calls per word, each a locked card call on SiFli. A non-empty one puts
  // the rest of that block after its text; the file goes back there and the rest is read word by word.
  std::string scratch;
  uint16_t first = 0;  // words whose ruby is resolved
  if (wc > 0) {
    const size_t start = file.position();
    std::string lengths(static_cast<size_t>(wc) * sizeof(uint32_t), '\0');
    const int got = static_cast<int>(file.read(reinterpret_cast<uint8_t*>(&lengths[0]), lengths.size()));
    size_t at = 0;
    while (first < wc && got > 0 && at + sizeof(uint32_t) <= static_cast<size_t>(got)) {
      uint32_t len;
      memcpy(&len, lengths.data() + at, sizeof(len));
      if (len != 0) break;
      at += sizeof(len);
      ++first;
    }
    if (first < wc) file.seek(start + at);  // a word with ruby: from it on, field by field
  }
  for (uint16_t i = first; i < wc; i++) {
    serialization::readString(file, scratch);
    if (scratch.empty()) continue;
    if (block->rubyTexts.empty()) {
      block->rubyTexts.resize(wc);
    }
    block->rubyTexts[i] = std::move(scratch);
  }

  // Style (alignment + margins/padding/indent), in one read.
  uint8_t style[kStyleBytes] = {};
  if (static_cast<int>(file.read(style, sizeof(style))) != static_cast<int>(sizeof(style))) {
    LOG_ERR("TXB", "Deserialization failed: short style");
    return nullptr;
  }
  const uint8_t* p = style;
  BlockStyle& blockStyle = block->blockStyle;
  getPod(p, blockStyle.alignment);
  getPod(p, blockStyle.textAlignDefined);
  getPod(p, blockStyle.marginTop);
  getPod(p, blockStyle.marginBottom);
  getPod(p, blockStyle.marginLeft);
  getPod(p, blockStyle.marginRight);
  getPod(p, blockStyle.paddingTop);
  getPod(p, blockStyle.paddingBottom);
  getPod(p, blockStyle.paddingLeft);
  getPod(p, blockStyle.paddingRight);
  getPod(p, blockStyle.textIndent);
  getPod(p, blockStyle.textIndentDefined);
  getPod(p, blockStyle.isRtl);
  getPod(p, blockStyle.directionDefined);
  getPod(p, blockStyle.characterSpacing);

  return block;
}
