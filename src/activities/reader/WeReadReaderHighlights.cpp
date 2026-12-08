#include "WeReadReaderHighlights.h"
#include "apps/WeReadInstall.h"

#include <Epub.h>
#include <Epub/Page.h>
#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>

#include <cstdlib>

#include "CrossPointSettings.h"
#include "activities/weread/WeReadBackground.h"
#include "components/UiDensity.h"
#include <bobo/time.h>
bool WeReadReaderHighlights::update(const Epub& epub, int spine, bool allowNetwork) {
  if (!weread::installed() || bookId_.empty() || spine < 0 || spine >= epub.getSpineItemsCount()) return false;
  bool changed = false;
  auto& worker = WeReadBackground::instance();
  if (spine != spine_) {
    if (active_) worker.cancel(jobGeneration_);
    active_ = false;
    requested_ = false;
    retryAt_ = 0;
    spine_ = spine;
    chapter_ = 0;
    chapterTitle_.clear();
    uint32_t tocIndex = 0, count = 0;
    bobo::storage::File file;
    auto record = makeUniqueNoThrow<WeReadStore::TocRecord>();
    if (record && WeReadStore::parseGeneratedChapterHref(epub.getSpineItem(spine).href, tocIndex) &&
        WeReadStore::openToc(WeReadStore::tocPath(bookId_.c_str()), file, count)) {
      const bool legacy = WeReadStore::legacyPackagedBook(WeReadStore::bookDirectory(bookId_.c_str()));
      if (legacy && tocIndex > 0) {
        for (uint32_t i = 0; i < count; ++i) {
          if (WeReadStore::readTocRecord(file, i, *record) && record->chapterIdx == tocIndex) {
            chapter_ = strtoul(record->chapterUid, nullptr, 10);
            break;
          }
        }
      } else if (WeReadStore::readTocRecord(file, tocIndex, *record))
        chapter_ = strtoul(record->chapterUid, nullptr, 10);
    }
    if (chapter_ && record) chapterTitle_ = record->title;
    const bool hadMarks = !data_.items.empty();
    data_.items.clear();
    if (chapter_ && enabled_) WeReadCommunity::loadHighlights(bookId_.c_str(), chapter_, data_);
    ++version_;
    changed = hadMarks || !data_.items.empty();
  }
  if (!chapter_ || !enabled_) return changed;
  if (active_ && jobGeneration_ != worker.generation()) {
    active_ = requested_ = false;
    retryAt_ = bobo::time::millis() + 1000;
  }
  if (active_ && !worker.busy() && worker.ready()) {
    const bool success = worker.takeResult();
    active_ = false;
    if (!success) {
      requested_ = false;
      retryAt_ = bobo::time::millis() + 30000;
    }
    if (success) {
      auto signature = [](const WeReadCommunity::HighlightPage& page) {
        uint32_t hash = 2166136261U;
        for (const auto& h : page.items) {
          for (unsigned char c : h.range) hash = (hash ^ c) * 16777619U;
          for (unsigned char c : h.text) hash = (hash ^ c) * 16777619U;
        }
        return hash;
      };
      const uint32_t before = signature(data_);
      if (WeReadCommunity::loadHighlights(bookId_.c_str(), chapter_, data_) && before != signature(data_)) {
        ++version_;
        changed = true;
      }
    }
  }
  if (allowNetwork && !requested_ && (!retryAt_ || static_cast<int32_t>(bobo::time::millis() - retryAt_) >= 0) &&
      SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE && !worker.busy()) {
    WeReadBackground::CommunityRequest req;
    req.chapter = chapter_;
    req.etag = data_.etag;
    if (worker.startCommunity(WeReadBackground::Job::Highlights, bookId_, req)) {
      active_ = requested_ = true;
      jobGeneration_ = worker.generation();
    } else
      retryAt_ = bobo::time::millis() + 5000;
  }
  return changed;
}
void WeReadReaderHighlights::cancel() {
  if (active_) WeReadBackground::instance().cancel(jobGeneration_);
}
std::string WeReadReaderHighlights::pageText(const Page& page) {
  std::string text;
  text.reserve(4096);
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto* block = static_cast<const PageLine*>(element.get())->getBlock();
    if (!block || !block->valid()) continue;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      if (text.size() > 8192) {
        return {};
      }
      text += WeReadCommunity::normalized(block->wordText(i));
    }
  }
  return text;
}
void WeReadReaderHighlights::prepare(const Page& page, GfxRenderer& renderer, int font, int left, int top) {
  const uint8_t next = 1 - published_.load();
  auto& regions = regions_[next];
  regions.count = 0;
  regions.version = version_;
  if (!enabled() || data_.items.empty()) {
    published_.store(next);
    return;
  }
  const auto text = pageText(page);
  for (size_t mark = 0; mark < data_.items.size() && regions.count < regions.spans.size(); ++mark) {
    const auto& h = data_.items[mark];
    if (h.chapterUid != chapter_) continue;
    const auto quote = WeReadCommunity::normalized(h.text);
    const auto match = WeReadCommunity::matchQuote(text, quote);
    if (!match) continue;
    size_t offset = 0;
    for (const auto& element : page.elements) {
      if (element->getTag() != TAG_PageLine) continue;
      const auto* line = static_cast<const PageLine*>(element.get());
      const auto* block = line->getBlock();
      if (!block || !block->valid()) continue;
      for (uint16_t i = 0; i < block->wordCount(); ++i) {
        const auto word = WeReadCommunity::normalized(block->wordText(i));
        const size_t end = offset + word.size();
        if (end > match.begin && offset < match.end && !word.empty()) {
          const int x = line->xPos + block->wordXpos(i) + left;
          const int y = line->yPos + top + block->getRubyShift(renderer.getFontAscenderSize(font));
          const int width = renderer.getTextAdvanceX(font, block->wordText(i), block->wordStyle(i));
          if (regions.count && regions.spans[regions.count - 1].item == mark &&
              regions.spans[regions.count - 1].y == y) {
            auto& previous = regions.spans[regions.count - 1];
            previous.width = std::max<int>(previous.width, x + width - previous.x);
          } else if (regions.count < regions.spans.size()) {
            regions.spans[regions.count++] = {
                static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(width),
                static_cast<int16_t>(renderer.getTextHeight(font) + 3), static_cast<uint8_t>(mark)};
          }
        }
        offset = end;
      }
    }
  }
  if (regions.count) LOG_DBG("COMM", "visible underline spans=%u", regions.count);
  published_.store(next, std::memory_order_release);
}
void WeReadReaderHighlights::paint(GfxRenderer& renderer) const {
  if (!enabled()) return;
  const auto& regions = regions_[published_.load(std::memory_order_acquire)];
  if (regions.version != version_) return;
  for (size_t i = 0; i < regions.count; ++i) {
    const auto& span = regions.spans[i];
    // Dash and stroke scale with the panel density: a 1 px dash all but
    // vanishes at ~300 ppi.
    const int y = span.y + span.height;
    for (int x = span.x; x < span.x + span.width; x += ui::px(5))
      for (int t = 0; t < ui::pick(1, 2); ++t)
        renderer.drawLine(x, y + t, std::min(x + ui::px(2), span.x + span.width - 1), y + t);
  }
}
const WeReadCommunity::Highlight* WeReadReaderHighlights::hit(int x, int y) const {
  if (!enabled()) return nullptr;
  const auto& regions = regions_[published_.load(std::memory_order_acquire)];
  if (regions.version != version_) return nullptr;
  for (size_t i = 0; i < regions.count; ++i) {
    const auto& s = regions.spans[i];
    if (x >= s.x - ui::px(4) && x < s.x + s.width + ui::px(4) && y >= s.y - ui::px(4) &&
        y < s.y + s.height + ui::px(10) && s.item < data_.items.size())
      return &data_.items[s.item];
  }
  return nullptr;
}
