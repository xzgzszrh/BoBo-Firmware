#pragma once

#include <GfxRenderer.h>

#include <string>

#include "ShelfGridGeometry.h"

// Offline cover presentation. Drawing only reads an existing BMP or paints
// the placeholder. Conversion is explicit and belongs outside render().
namespace ui::CoverService {
// A portrait page fits three across and three down. The short landscape page
// holds a single row, widened so covers keep their portrait size.
constexpr int kPortraitColumns = ui::pick(3, 4);
constexpr int kPortraitRows = 3;
constexpr int kLandscapeColumns = ui::pick(5, 7);
// One row in landscape on both screens: two rows on the 480 px-tall S3 would
// leave ~25 px covers.
constexpr int kLandscapeRows = 1;

constexpr int kThumbWidth = ui::pick(112, 132);
constexpr int kThumbHeight = ui::pick(164, 190);

inline bool landscapeGrid(const GfxRenderer& renderer) {
  return renderer.getOrientation() == GfxRenderer::Orientation::LandscapeClockwise ||
         renderer.getOrientation() == GfxRenderer::Orientation::LandscapeCounterClockwise;
}

inline int itemsPerPage(const GfxRenderer& renderer) {
  return landscapeGrid(renderer) ? kLandscapeColumns * kLandscapeRows : kPortraitColumns * kPortraitRows;
}

// Lays out one shelf page inside `content`. Covers keep the cached thumbnail
// size so they blit 1:1, shrinking (aspect kept) only when the page cannot
// hold it. `captionHeight` is reserved under every cover; `minimumGap` is the
// least space between covers and between a cover and its caption.
inline ShelfGridGeometry gridLayout(const GfxRenderer& renderer, const Rect& content, const int sidePadding,
                                        const int captionHeight, const int minimumGap) {
  ShelfGridGeometry layout;
  const bool landscape = landscapeGrid(renderer);
  layout.columns = landscape ? kLandscapeColumns : kPortraitColumns;
  layout.rows = landscape ? kLandscapeRows : kPortraitRows;
  layout.itemsPerPage = layout.columns * layout.rows;
  layout.titleGap = minimumGap;
  layout.availableX = content.x + sidePadding;
  layout.availableWidth = std::max(1, content.width - sidePadding * 2);
  layout.top = content.y;
  const int availableHeight = std::max(1, content.height);
  const int maxCoverWidth = std::max(1, (layout.availableWidth - minimumGap * (layout.columns + 1)) / layout.columns);
  const int maxCoverHeight =
      std::max(1, (availableHeight - minimumGap * (layout.rows + 1)) / layout.rows - layout.titleGap - captionHeight);
  const float scale = std::min({1.0f, static_cast<float>(maxCoverWidth) / kThumbWidth,
                                static_cast<float>(maxCoverHeight) / kThumbHeight});
  layout.coverWidth = std::max(1, static_cast<int>(kThumbWidth * scale));
  layout.coverHeight = std::max(1, static_cast<int>(kThumbHeight * scale));
  layout.itemHeight = layout.coverHeight + layout.titleGap + captionHeight;
  layout.columnGap = std::max(0, (layout.availableWidth - layout.columns * layout.coverWidth) / (layout.columns + 1));
  layout.rowGap = std::max(0, (availableHeight - layout.rows * layout.itemHeight) / (layout.rows + 1));
  return layout;
}

std::string cachedCoverPath(const std::string& bookDir);
bool drawCachedCover(const GfxRenderer& renderer, const std::string& bookDir, const Rect& bounds);
void drawCoverPlaceholderCard(const GfxRenderer& renderer, const std::string& title, const Rect& bounds);
bool drawCoverOrPlaceholder(const GfxRenderer& renderer, const std::string& bookDir, const std::string& title,
                            const Rect& bounds);
std::string largeCoverPath(const std::string& bookDir, int width, int height);
bool drawLargeCover(const GfxRenderer& renderer, const std::string& bookDir, const Rect& bounds);
bool buildLargeCover(const std::string& bookDir, int width, int height);
bool restoreCoverFromSource(const std::string& bookDir);
bool writeCoverThumb(const std::string& source, bool isJpeg, const std::string& bookDir);
}  // namespace ui::CoverService
