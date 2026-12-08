#pragma once
#include <bobo/storage.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "FootnoteEntry.h"
#include "PageLink.h"
#include "blocks/ImageBlock.h"
#include "blocks/TextBlock.h"

enum PageElementTag : uint8_t {
  TAG_PageLine = 1,
  TAG_PageImage = 2,
  TAG_PageHorizontalRule = 3,
};

// represents something that has been added to a page
class PageElement {
 public:
  int16_t xPos;
  int16_t yPos;
  explicit PageElement(const int16_t xPos, const int16_t yPos) : xPos(xPos), yPos(yPos) {}
  virtual ~PageElement() = default;
  virtual void render(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) = 0;
  virtual bool serialize(bobo::storage::File& file) = 0;
  virtual PageElementTag getTag() const = 0;  // Add type identification
};

// a line from a block element
class PageLine final : public PageElement {
  std::unique_ptr<TextBlock> block;

 public:
  PageLine(std::unique_ptr<TextBlock> block, const int16_t xPos, const int16_t yPos)
      : PageElement(xPos, yPos), block(std::move(block)) {}
  // 文字下划线: render() also rules each text line (TextBlock::renderRule). The reader sets it from its
  // setting before drawing a page; a render-time choice, so cached pages need no rebuild.
  static inline bool ruledLines = false;
  // 粗体文本 (the reader's 主题与设置): render() strikes each text line twice, 1 px apart. Set like
  // ruledLines; the layout is the same, so cached pages need no rebuild.
  static inline bool boldText = false;
  const TextBlock* getBlock() const { return block.get(); }
  void render(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) override;
  bool serialize(bobo::storage::File& file) override;
  PageElementTag getTag() const override { return TAG_PageLine; }
  static std::unique_ptr<PageLine> deserialize(bobo::storage::File& file);
};

// New PageImage class
class PageImage final : public PageElement {
  std::unique_ptr<ImageBlock> imageBlock;

 public:
  PageImage(std::unique_ptr<ImageBlock> block, const int16_t xPos, const int16_t yPos)
      : PageElement(xPos, yPos), imageBlock(std::move(block)) {}
  void render(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) override;
  void renderPlaceholder(GfxRenderer& renderer, int xOffset, int yOffset) const;
  bool serialize(bobo::storage::File& file) override;
  PageElementTag getTag() const override { return TAG_PageImage; }
  static std::unique_ptr<PageImage> deserialize(bobo::storage::File& file);
  const ImageBlock& getImageBlock() const { return *imageBlock; }
};

class PageHorizontalRule final : public PageElement {
  uint16_t width;
  uint8_t thickness;

 public:
  PageHorizontalRule(uint16_t width, uint8_t thickness, const int16_t xPos, const int16_t yPos)
      : PageElement(xPos, yPos), width(width), thickness(thickness) {}

  void render(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) override;
  bool serialize(bobo::storage::File& file) override;
  PageElementTag getTag() const override { return TAG_PageHorizontalRule; }
  static std::unique_ptr<PageHorizontalRule> deserialize(bobo::storage::File& file);
};

class Page {
 public:
  // the list of block index and line numbers on this page
  std::vector<std::unique_ptr<PageElement>> elements;
  std::vector<FootnoteEntry> footnotes;
  static constexpr uint16_t MAX_FOOTNOTES_PER_PAGE = 16;
  std::vector<PageLink> links;
  static constexpr uint16_t MAX_LINKS_PER_PAGE = 32;

  // Zero-based visible-codepoint offset where this page starts. Not part of the serialized page
  // body (it lives in the section's visible-offset LUT); Section::loadPage* fills it in from the
  // build LUT or the on-disk LUT while the page file is already open, so the reader can persist
  // progress without a second section-file open per page turn.
  uint32_t visibleTextOffset = 0;

  void addFootnote(const char* number, const char* href) {
    if (footnotes.size() >= MAX_FOOTNOTES_PER_PAGE) return;  // Cap per-page footnotes
    FootnoteEntry entry;
    strncpy(entry.number, number, sizeof(entry.number) - 1);
    entry.number[sizeof(entry.number) - 1] = '\0';
    strncpy(entry.href, href, sizeof(entry.href) - 1);
    entry.href[sizeof(entry.href) - 1] = '\0';
    footnotes.push_back(entry);
  }

  bool addLink(const char* href, int16_t x, int16_t y, int16_t width, int16_t height) {
    if (!href || width <= 0 || height <= 0 || links.size() >= MAX_LINKS_PER_PAGE) {
      return false;
    }
    const size_t hrefLen = strnlen(href, sizeof(PageLink::href));
    if (hrefLen == 0 || hrefLen == sizeof(PageLink::href)) {
      return false;
    }
    links.emplace_back();
    auto& link = links.back();
    memcpy(link.href, href, hrefLen + 1);
    link.x = x;
    link.y = y;
    link.width = width;
    link.height = height;
    return true;
  }

  void render(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) const;
  void renderImages(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) const;
  void renderWithImagePlaceholders(GfxRenderer& renderer, int fontId, int xOffset, int yOffset) const;
  bool serialize(bobo::storage::File& file) const;
  static std::unique_ptr<Page> deserialize(bobo::storage::File& file);

  // Check if page contains any images (used to force full refresh)
  bool hasImages() const {
    return std::any_of(elements.begin(), elements.end(),
                       [](const std::unique_ptr<PageElement>& el) { return el->getTag() == TAG_PageImage; });
  }

  // Images laid out at `minPixels` or more (width x height); `undecoded`: only those whose
  // decoded cache is not built yet.
  bool hasImagesOfAtLeast(const int minPixels, const bool undecoded = false) const {
    return std::any_of(elements.begin(), elements.end(), [=](const std::unique_ptr<PageElement>& element) {
      if (element->getTag() != TAG_PageImage) return false;
      const auto& image = static_cast<const PageImage&>(*element).getImageBlock();
      return image.getWidth() * image.getHeight() >= minPixels && (!undecoded || image.needsDecode());
    });
  }
};
