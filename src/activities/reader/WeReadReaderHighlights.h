#pragma once
#include <array>
#include <atomic>

#include "activities/weread/WeReadCommunityStore.h"
#include "apps/WeReadInstall.h"
class Epub;
class Page;
class GfxRenderer;
class WeReadReaderHighlights {
 public:
  void setBook(const char* id) {
    if (!weread::installed()) return;
    bookId_ = id;
    enabled_ = WeReadCommunity::highlightsEnabled(id);
  }
  bool enabled() const { return !bookId_.empty() && weread::installed() && enabled_; }
  void setEnabled(bool enabled) {
    if (bookId_.empty() || !weread::installed()) return;
    enabled_ = enabled;
    cancel();
    spine_ = -1;
    WeReadCommunity::saveHighlightsEnabled(bookId_.c_str(), enabled);
  }
  const std::string& bookId() const {
    static const std::string empty;
    return weread::installed() ? bookId_ : empty;
  }
  const std::string& chapterTitle() const { return chapterTitle_; }
  uint32_t chapter() const { return chapter_; }
  bool update(const Epub& epub, int spine, bool allowNetwork = true);
  void prepare(const Page& page, GfxRenderer& renderer, int fontId, int left, int top);
  void paint(GfxRenderer& renderer) const;
  const WeReadCommunity::Highlight* hit(int x, int y) const;
  void cancel();
  static std::string pageText(const Page& page);

 private:
  struct Span {
    int16_t x = 0, y = 0, width = 0, height = 0;
    uint8_t item = 0;
  };
  struct Regions {
    std::array<Span, 64> spans{};
    uint8_t count = 0;
    uint32_t version = 0;
  };
  std::array<Regions, 2> regions_{};
  std::atomic<uint8_t> published_{0};
  WeReadCommunity::HighlightPage data_;
  std::string bookId_, chapterTitle_;
  uint32_t chapter_ = 0, version_ = 0, jobGeneration_ = 0, observedGeneration_ = 0, retryAt_ = 0;
  int spine_ = -1;
  bool active_ = false, requested_ = false, enabled_ = true;
};
