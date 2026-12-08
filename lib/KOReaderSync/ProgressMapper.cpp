#include "ProgressMapper.h"

#include <bobo/log.h>
#include <cstddef>
#include <optional>
#include <string>
#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>

#include "ChapterXPathResolver.h"
#include "ParagraphStreamer.h"

using progressMapperDetail::MAX_XPATH_DEPTH;
using progressMapperDetail::ParagraphStreamer;
using progressMapperDetail::XPathStep;

namespace {
int parseIndex(const std::string& xpath, const char* prefix, bool last = false) {
  const size_t prefixLen = strlen(prefix);
  const size_t pos = last ? xpath.rfind(prefix) : xpath.find(prefix);
  if (pos == std::string::npos) return -1;
  const size_t numStart = pos + prefixLen;
  const size_t numEnd = xpath.find(']', numStart);
  if (numEnd == std::string::npos || numEnd == numStart) return -1;
  int val = 0;
  for (size_t i = numStart; i < numEnd; i++) {
    if (xpath[i] < '0' || xpath[i] > '9') return -1;
    val = val * 10 + (xpath[i] - '0');
  }
  return val;
}

int parseCharOffset(const std::string& xpath) {
  const size_t textPos = xpath.rfind("text()");
  const size_t dotPos = (textPos != std::string::npos) ? xpath.find('.', textPos) : xpath.rfind('.');
  if (dotPos == std::string::npos || dotPos + 1 >= xpath.size()) return 0;
  int val = 0;
  for (size_t i = dotPos + 1; i < xpath.size(); i++) {
    if (xpath[i] < '0' || xpath[i] > '9') return 0;
    val = val * 10 + (xpath[i] - '0');
  }
  return val;
}

// Parse the N from text()[N] in the XPath (1-based; defaults to 1 if absent or 1).
int parseTextNodeIndex(const std::string& xpath) {
  const size_t textPos = xpath.rfind("text()[");
  if (textPos == std::string::npos) return 1;
  const size_t numStart = textPos + 7;  // strlen("text()[")
  const size_t numEnd = xpath.find(']', numStart);
  if (numEnd == std::string::npos || numEnd == numStart) return 1;
  int val = 0;
  for (size_t i = numStart; i < numEnd; i++) {
    if (xpath[i] < '0' || xpath[i] > '9') return 1;
    val = val * 10 + (xpath[i] - '0');
  }
  return val > 0 ? val : 1;
}

bool isChapterStartXPath(const std::string& xpath) {
  if (xpath.find("/p[") != std::string::npos || xpath.find("/li[") != std::string::npos) {
    return false;
  }

  static constexpr char kDocFragment[] = "/body/DocFragment[";
  const size_t docFragPos = xpath.find(kDocFragment);
  if (docFragPos == std::string::npos) {
    return false;
  }
  const size_t docFragEnd = xpath.find(']', docFragPos + strlen(kDocFragment));
  if (docFragEnd == std::string::npos) {
    return false;
  }
  if (docFragEnd + 1 == xpath.size()) {
    return true;
  }
  if (xpath[docFragEnd + 1] == '.') {
    if (docFragEnd + 2 >= xpath.size()) {
      return false;
    }
    for (size_t i = docFragEnd + 2; i < xpath.size(); i++) {
      if (xpath[i] != '0') return false;
    }
    return true;
  }

  static constexpr char kDocBody[] = "]/body";
  const size_t docBodyPos = xpath.find(kDocBody);
  if (docBodyPos == std::string::npos) {
    return false;
  }
  size_t bodyContentStart = docBodyPos + strlen(kDocBody);
  if (bodyContentStart == xpath.size()) {
    return true;
  }
  if (xpath[bodyContentStart] != '/') {
    return false;
  }
  bodyContentStart++;
  if (bodyContentStart == xpath.size()) {
    return true;
  }

  const size_t dotPos = xpath.rfind('.');
  if (dotPos == std::string::npos || dotPos <= bodyContentStart || dotPos + 1 >= xpath.size()) {
    return false;
  }
  size_t terminalEnd = dotPos;
  static constexpr char kTextNode[] = "/text()";
  const size_t textNodePos = xpath.rfind(kTextNode, dotPos);
  if (textNodePos != std::string::npos && textNodePos >= bodyContentStart) {
    terminalEnd = textNodePos;
  }
  if (xpath.find('/', bodyContentStart) < terminalEnd) {
    return false;
  }

  for (size_t i = dotPos + 1; i < xpath.size(); i++) {
    if (xpath[i] != '0') return false;
  }
  return parseTextNodeIndex(xpath) <= 1;
}

bool isBodyTextXPath(const std::string& xpath) {
  static constexpr char kBodyFrag[] = "/body/DocFragment[";
  const size_t fragPos = xpath.find(kBodyFrag);
  if (fragPos == std::string::npos) return false;
  const size_t afterBracket = xpath.find(']', fragPos + strlen(kBodyFrag));
  if (afterBracket == std::string::npos) return false;
  static constexpr char kBody[] = "/body/";
  if (xpath.compare(afterBracket + 1, strlen(kBody), kBody) != 0) return false;
  const size_t contentPos = afterBracket + 1 + strlen(kBody);
  return xpath.compare(contentPos, strlen("text()"), "text()") == 0;
}

// Parse the XPath segment between /body/DocFragment[N]/body/ and the terminal position
// into an ordered sequence of steps. Returns step count, 0 on failure.
// Example input: "/body/DocFragment[1]/body/div[1]/ul/li[4]/text()[1].51"
// Fills steps with: {div,1}, {ul,1}, {li,4}
int parseXPathSteps(const std::string& xpath, XPathStep steps[MAX_XPATH_DEPTH]) {
  static const char kBodyFrag[] = "/body/DocFragment[";
  const size_t fragPos = xpath.find(kBodyFrag);
  if (fragPos == std::string::npos) return 0;
  const size_t afterBracket = xpath.find(']', fragPos + strlen(kBodyFrag));
  if (afterBracket == std::string::npos) return 0;
  static const char kBody[] = "/body/";
  if (xpath.compare(afterBracket + 1, strlen(kBody), kBody) != 0) return 0;
  size_t pos = afterBracket + 1 + strlen(kBody);

  size_t stepsEnd = xpath.rfind("/text()");
  if (stepsEnd == std::string::npos) {
    stepsEnd = xpath.rfind('.');
    if (stepsEnd == std::string::npos || stepsEnd <= pos || stepsEnd + 1 >= xpath.size()) return 0;
    for (size_t i = stepsEnd + 1; i < xpath.size(); i++) {
      if (xpath[i] < '0' || xpath[i] > '9') return 0;
    }
  }
  if (stepsEnd <= pos) return 0;

  int count = 0;
  while (pos < stepsEnd && count < MAX_XPATH_DEPTH) {
    const size_t slash = xpath.find('/', pos);
    const size_t segEnd = (slash < stepsEnd) ? slash : stepsEnd;

    XPathStep& step = steps[count];
    const size_t bracket = xpath.find('[', pos);
    const size_t nameEnd = (bracket != std::string::npos && bracket < segEnd) ? bracket : segEnd;
    const size_t nameLen = nameEnd - pos;
    if (nameLen == 0 || nameLen >= sizeof(step.tag)) return 0;
    memcpy(step.tag, xpath.c_str() + pos, nameLen);
    step.tag[nameLen] = '\0';

    if (bracket != std::string::npos && bracket < segEnd) {
      const size_t closeBracket = xpath.find(']', bracket + 1);
      if (closeBracket == std::string::npos || closeBracket > segEnd) return 0;
      int idx = 0;
      for (size_t i = bracket + 1; i < closeBracket; i++) {
        if (xpath[i] < '0' || xpath[i] > '9') return 0;
        idx = idx * 10 + (xpath[i] - '0');
      }
      step.siblingIndex = idx;
    } else {
      step.siblingIndex = 0;
    }

    count++;
    pos = (slash < stepsEnd) ? slash + 1 : stepsEnd;
  }
  return count;
}

bool streamSpine(const Epub& epub, int spineIndex, ParagraphStreamer& s) {
  const auto href = epub.getSpineItem(spineIndex).href;
  return !href.empty() && epub.readItemContentsToStream(href, s, 1024);
}
}  // namespace

namespace {
float clamp01(const float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

uint32_t offsetOf(const ParagraphStreamer& s) {
  return static_cast<uint32_t>(std::min<size_t>(s.getTargetVisChars(), UINT32_MAX));
}

// Streams spine `spine` through a resolver built from `args`; the matched
// visible offset, or nullopt.
template <typename... Args>
std::optional<uint32_t> resolve(const Epub& epub, const int spine, Args&&... args) {
  // ~300 bytes of scanner state: heap, not the worker's stack.
  auto s = makeUniqueNoThrow<ParagraphStreamer>(std::forward<Args>(args)...);
  if (!s) {
    LOG_ERR("PM", "OOM: XPath scanner");
    return std::nullopt;
  }
  if (!streamSpine(epub, spine, *s) || !s->found()) return std::nullopt;
  return offsetOf(*s);
}
}  // namespace

std::string ProgressMapper::toXPath(const Epub& epub, const int spine, const std::optional<uint32_t> visibleOffset,
                                    const float intraSpine) {
  if (spine < 0 || spine >= epub.getSpineItemsCount()) return "";
  const float intra = clamp01(intraSpine);
  std::string xpath;
  if (visibleOffset.has_value()) {
    xpath = ChapterXPathResolver::findXPathForVisibleTextOffset(epub, spine, *visibleOffset);
  }
  if (xpath.empty()) xpath = ChapterXPathResolver::findXPathForProgress(epub, spine, intra);
  if (xpath.empty()) xpath = generateXPath(epub, spine, intra);
  LOG_DBG("PM", "-> spine=%d offset=%d intra=%.3f %s", spine, visibleOffset ? static_cast<int>(*visibleOffset) : -1,
          static_cast<double>(intra), xpath.c_str());
  return xpath;
}

bool ProgressMapper::fromXPath(const Epub& epub, const std::string& xpath, const float percentage,
                               MappedPosition& out) {
  out = MappedPosition{};
  const int spineCount = epub.getSpineItemsCount();
  if (spineCount <= 0) return false;
  const size_t bookSize = epub.getBookSize();
  const size_t targetBytes = static_cast<size_t>(static_cast<float>(bookSize) * clamp01(percentage));

  int percentSpine = spineCount - 1;
  for (int i = 0; i < spineCount; i++) {
    if (epub.getCumulativeSpineItemSize(i) >= targetBytes) {
      percentSpine = i;
      break;
    }
  }
  const int docFrag = parseIndex(xpath, "/body/DocFragment[");
  const int xpathSpine = docFrag >= 1 && docFrag <= spineCount ? docFrag - 1 : -1;
  out.spine = xpathSpine >= 0 ? xpathSpine : percentSpine;

  // Only a DocFragment XPointer names a place in this book's items; others
  // (KOReader's plain-text documents, page numbers) fall back to the percentage.
  if (xpathSpine >= 0) {
    const int charOffset = parseCharOffset(xpath);
    const int textNode = parseTextNodeIndex(xpath);
    std::optional<uint32_t> offset;
    auto steps = makeUniqueNoThrow<XPathStep[]>(MAX_XPATH_DEPTH);
    const int stepCount = steps ? parseXPathSteps(xpath, steps.get()) : 0;
    if (stepCount > 0) {
      offset = resolve(epub, out.spine, steps.get(), stepCount, charOffset, textNode);
      // Some producers omit an unindexed wrapper: retry with the first step at
      // any body depth, only after the exact path failed.
      if (!offset) offset = resolve(epub, out.spine, steps.get(), stepCount, charOffset, textNode, true);
    } else if (isBodyTextXPath(xpath)) {
      offset = resolve(epub, out.spine, true, charOffset, textNode);
    } else if (const int paragraph = parseIndex(xpath, "/p[", true); paragraph > 0) {
      offset = resolve(epub, out.spine, paragraph, charOffset, textNode);
    }
    if (!offset && isChapterStartXPath(xpath)) offset = 0;
    if (offset) {
      out.visibleOffset = offset;
      out.fromXPath = true;
      LOG_DBG("PM", "<- %s -> spine=%d offset=%u", xpath.c_str(), out.spine, static_cast<unsigned>(*offset));
      return true;
    }
  }

  const size_t before = out.spine > 0 ? epub.getCumulativeSpineItemSize(out.spine - 1) : 0;
  const size_t size = epub.getCumulativeSpineItemSize(out.spine) - before;
  out.chapterFraction = out.spine == percentSpine && size > 0 && targetBytes > before
                            ? clamp01(static_cast<float>(targetBytes - before) / static_cast<float>(size))
                            : 0.0f;
  LOG_DBG("PM", "<- %.2f%% %s -> spine=%d fraction=%.3f", static_cast<double>(percentage * 100), xpath.c_str(),
          out.spine, static_cast<double>(out.chapterFraction));
  return true;
}

size_t ProgressMapper::visibleChars(const Epub& epub, const int spine) {
  if (spine < 0 || spine >= epub.getSpineItemsCount()) return 0;
  auto s = makeUniqueNoThrow<ParagraphStreamer>(static_cast<size_t>(SIZE_MAX));
  if (!s || !streamSpine(epub, spine, *s)) return 0;
  return s->getTotalVisChars();
}

std::string ProgressMapper::generateXPath(const Epub& epub, const int spine, const float intra) {
  const std::string base = "/body/DocFragment[" + std::to_string(spine + 1) + "]/body";
  if (intra <= 0.0f) return base;
  size_t spineSize = 0;
  const auto href = epub.getSpineItem(spine).href;
  if (href.empty() || !epub.getItemSize(href, &spineSize) || spineSize == 0) return base;
  auto s = makeUniqueNoThrow<ParagraphStreamer>(static_cast<size_t>(static_cast<float>(spineSize) * intra));
  if (!s || !streamSpine(epub, spine, *s)) return base;
  const int p = s->paragraphCount();
  return p > 0 ? base + "/p[" + std::to_string(p) + "]" : base;
}
