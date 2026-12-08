#include "CoverService.h"

#include <Bitmap.h>
#include <bobo/storage.h>
#include <JpegToBmpConverter.h>
#include <bobo/log.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <PngToBmpConverter.h>
#include <WeReadStore.h>  // private adapter to the existing on-card WeRead cache layout

namespace ui::CoverService {
static_assert(kThumbWidth == WeReadStore::kCoverThumbWidth && kThumbHeight == WeReadStore::kCoverThumbHeight);
// Thumbnail to draw for `bookDir`: the current-size one, else the older one
// until the cover is regenerated. Empty when neither exists.
std::string cachedCoverPath(const std::string& bookDir) {
  std::string path = WeReadStore::coverPath(bookDir);
  if (bobo::storage::exists(path.c_str())) return path;
  path = WeReadStore::legacyCoverPath(bookDir);
  return bobo::storage::exists(path.c_str()) ? path : std::string();
}

// Draws the cached cover for `bookDir` fitted inside `bounds`, preserving the
// aspect ratio. Returns false when there is no cached cover yet, so the caller
// can fall back to a placeholder.
bool drawCachedCover(const GfxRenderer& renderer, const std::string& bookDir, const Rect& bounds) {
  const std::string path = cachedCoverPath(bookDir);
  bobo::storage::File file;
  if (path.empty() || !bobo::storage::openFileForRead("WR", path, file)) return false;
  Bitmap bitmap(file);
  if (bounds.width <= 0 || bounds.height <= 0 || bitmap.parseHeaders() != BmpReaderError::Ok) return false;

  const float scale = std::min({1.0f, static_cast<float>(bounds.width) / bitmap.getWidth(),
                                static_cast<float>(bounds.height) / bitmap.getHeight()});
  const int width = std::max(1, static_cast<int>(bitmap.getWidth() * scale));
  const int height = std::max(1, static_cast<int>(bitmap.getHeight() * scale));
  return renderer.drawBitmap(bitmap, bounds.x + (bounds.width - width) / 2, bounds.y + (bounds.height - height) / 2,
                      bounds.width, bounds.height);
}

// A book without cover art: CrossPoint's default cover, the same on every
// screen (BaseTheme::drawCoverPlaceholder). The title is shown beside it.
void drawCoverPlaceholderCard(const GfxRenderer& renderer, const std::string& title, const Rect& bounds) {
  (void)title;
  BaseTheme::drawCoverPlaceholder(renderer, bounds);
}

bool drawCoverOrPlaceholder(const GfxRenderer& renderer, const std::string& bookDir, const std::string& title,
                                   const Rect& bounds) {
  if (!bookDir.empty() && drawCachedCover(renderer, bookDir, bounds)) {
    return true;
  }
  drawCoverPlaceholderCard(renderer, title, bounds);
  return false;
}

// Converts `imagePath` into the shelf thumbnail for `bookDir`. Only a complete
// image is published: the render task may be reading the previous thumbnail.
bool writeCoverThumb(const std::string& imagePath, const bool isJpeg, const std::string& bookDir) {
  const std::string bmpPath = WeReadStore::coverPath(bookDir);
  const std::string stagingPath = bmpPath + ".tmp";
  bobo::storage::File inImg;
  bobo::storage::File outBmp;
  if (!bobo::storage::openFileForRead("WR", imagePath, inImg) || !bobo::storage::openFileForWrite("WR", stagingPath, outBmp)) {
    if (inImg.isOpen()) inImg.close();
    if (outBmp.isOpen()) outBmp.close();
    if (bobo::storage::exists(stagingPath.c_str())) bobo::storage::remove(stagingPath.c_str());
    return false;
  }
  const bool converted = isJpeg ? JpegToBmpConverter::jpegFileToBmpStreamWithSize(
                                      inImg, outBmp, WeReadStore::kCoverThumbWidth, WeReadStore::kCoverThumbHeight)
                                : PngToBmpConverter::pngFileToBmpStreamWithSize(
                                      inImg, outBmp, WeReadStore::kCoverThumbWidth, WeReadStore::kCoverThumbHeight);
  inImg.close();
  outBmp.close();
  if (!converted || !WeReadStore::atomicReplace(stagingPath, bmpPath)) {
    bobo::storage::remove(stagingPath.c_str());
    return false;
  }
  const std::string legacy = WeReadStore::legacyCoverPath(bookDir);
  if (bobo::storage::exists(legacy.c_str())) bobo::storage::remove(legacy.c_str());
  return true;
}

// The book card's cover, rendered once from the retained source image at the
// card's size. False when there is no source, so the caller draws the thumb.
std::string largeCoverPath(const std::string& bookDir, const int width, const int height) {
  char name[48];
  snprintf(name, sizeof(name), "/cover.%dx%d.card.bmp", width, height);
  return bookDir + name;
}

// Renders the card-size cover from the retained source image without drawing
// it, so a screen can prepare covers between renders. True when it exists.
bool buildLargeCover(const std::string& bookDir, const int width, const int height) {
  if (bookDir.empty() || width < 1 || height < 1 || width > 512 || height > 512) return false;
  const std::string path = largeCoverPath(bookDir, width, height);
  if (bobo::storage::exists(path.c_str())) return true;
  for (const bool isJpeg : {true, false}) {
    const std::string source = bookDir + (isJpeg ? "/cover.source.jpg" : "/cover.source.png");
    if (!bobo::storage::exists(source.c_str())) continue;
    const std::string staging = path + ".tmp";
    bobo::storage::File in, out;
    if (!bobo::storage::openFileForRead("WR", source, in) || !bobo::storage::openFileForWrite("WR", staging, out)) return false;
    const bool converted = isJpeg ? JpegToBmpConverter::jpegFileToBmpStreamWithSize(in, out, width, height)
                                  : PngToBmpConverter::pngFileToBmpStreamWithSize(in, out, width, height);
    in.close();
    out.close();
    if (!converted || !WeReadStore::atomicReplace(staging, path)) {
      bobo::storage::remove(staging.c_str());
      return false;
    }
    return true;
  }
  return false;
}

bool drawLargeCover(const GfxRenderer& renderer, const std::string& bookDir, const Rect& bounds) {
  const std::string path = largeCoverPath(bookDir, bounds.width, bounds.height);
  bobo::storage::File file;
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::openFileForRead("WR", path, file)) return false;
  Bitmap bitmap(file);
  if (bounds.width <= 0 || bounds.height <= 0 || bitmap.parseHeaders() != BmpReaderError::Ok) return false;
  const int width = std::min(bounds.width, static_cast<int>(bitmap.getWidth()));
  const int height = std::min(bounds.height, static_cast<int>(bitmap.getHeight()));
  return renderer.drawBitmap(bitmap, bounds.x + (bounds.width - width) / 2, bounds.y + (bounds.height - height) / 2,
                      bounds.width, bounds.height);
}

// Rebuilds a missing thumbnail from the retained source image, offline.
bool restoreCoverFromSource(const std::string& bookDir) {
  for (const bool isJpeg : {true, false}) {
    const std::string source = bookDir + (isJpeg ? "/cover.source.jpg" : "/cover.source.png");
    if (bobo::storage::exists(source.c_str())) return writeCoverThumb(source, isJpeg, bookDir);
  }
  return false;
}

}  // namespace ui::CoverService
