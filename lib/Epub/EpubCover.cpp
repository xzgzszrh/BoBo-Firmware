// Epub cover and thumbnail generation (JPG/PNG -> BMP), including the
// metadata-only cover lookup used before a book's caches exist.
#include <FsHelpers.h>
#include <bobo/storage.h>
#include <JpegToBmpConverter.h>
#include <bobo/log.h>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <Memory.h>
#include <PngToBmpConverter.h>
#include <TxtBook.h>
#include <ZipFile.h>
#if defined(ENABLE_CHINESE_VERSION)
#include <WeReadStore.h>
#include "../../src/apps/WeReadInstall.h"
#endif

#include <string>

#include "Epub.h"

namespace {
// Extracts the cover image item `href` to `tempPath`, converts it into a BMP at
// `destPath` via `convert(source, bmp)`, then removes the temporary file (and the
// BMP when the conversion failed).
template <typename Convert>
bool convertCoverImage(const Epub& epub, const std::string& href, const std::string& tempPath,
                       const std::string& destPath, const char* failMessage, const char* doneMessage, Convert convert) {
  if (!epub.extractItemToFile(href, tempPath)) return false;

  bobo::storage::File source;
  if (!bobo::storage::openFileForRead("EBP", tempPath, source)) {
    return false;
  }

  bobo::storage::File bmp;
  if (!bobo::storage::openFileForWrite("EBP", destPath, bmp)) {
    return false;
  }
  const bool success = convert(source, bmp);
  // Explicitly close() files before calling Storage.remove()
  source.close();
  bmp.close();
  bobo::storage::remove(tempPath.c_str());

  if (!success) {
    LOG_ERR("EBP", "%s", failMessage);
    bobo::storage::remove(destPath.c_str());
  }
  LOG_DBG("EBP", "%s, success: %s", doneMessage, success ? "yes" : "no");
  return success;
}

// Converts a JPG/PNG file on the SD card into a 1-bit thumbnail BMP.
bool convertImageFileToThumb(const std::string& imagePath, const std::string& destPath, const int height) {
  const bool isJpg = FsHelpers::hasJpgExtension(imagePath);
  if (!isJpg && !FsHelpers::hasPngExtension(imagePath)) return false;
  bobo::storage::File src, dst;
  if (!bobo::storage::openFileForRead("EBP", imagePath, src) || !bobo::storage::openFileForWrite("EBP", destPath, dst)) return false;
  const int width = height * 0.6;
  const bool success = isJpg ? JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(src, dst, width, height)
                             : PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(src, dst, width, height);
  src.close();
  dst.close();
  if (!success) bobo::storage::remove(destPath.c_str());
  return success;
}

// Converts a JPG/PNG file on the SD card into a full cover BMP; a BMP is copied as is.
bool convertImageFileToCover(const std::string& imagePath, const std::string& destPath, const bool cropped,
                             const bool originalThresholds) {
  const bool isJpg = FsHelpers::hasJpgExtension(imagePath);
  const bool isPng = FsHelpers::hasPngExtension(imagePath);
  const bool isBmp = FsHelpers::hasBmpExtension(imagePath);
  if (!isJpg && !isPng && !isBmp) return false;
  bobo::storage::File src, dst;
  if (!bobo::storage::openFileForRead("EBP", imagePath, src) || !bobo::storage::openFileForWrite("EBP", destPath, dst)) return false;
  bool success = false;
  if (isBmp) {
    constexpr size_t COPY_CHUNK = 4096;
    auto chunk = makeUniqueNoThrow<uint8_t[]>(COPY_CHUNK);
    int got = 0;
    success = chunk != nullptr;
    while (success && (got = src.read(chunk.get(), COPY_CHUNK)) > 0) {
      success = dst.write(chunk.get(), static_cast<size_t>(got)) == static_cast<size_t>(got);
    }
    success = success && got == 0;
  } else {
    success = isJpg ? JpegToBmpConverter::jpegFileToBmpStream(src, dst, cropped, originalThresholds)
                    : PngToBmpConverter::pngFileToBmpStream(src, dst, cropped, originalThresholds);
  }
  src.close();
  dst.close();
  if (!success) bobo::storage::remove(destPath.c_str());
  return success;
}
}  // namespace

std::string Epub::getCoverBmpPath(bool cropped, bool originalThresholds) const {
  const auto coverFileName =
      std::string("cover") + (originalThresholds ? "_original" : "_legacy_v2") + (cropped ? "_crop" : "");
  return cachePath + "/" + coverFileName + ".bmp";
}

bool Epub::generateCoverBmp(bool cropped, bool originalThresholds) const {
  const std::string coverBmpPath = getCoverBmpPath(cropped, originalThresholds);
  // Already generated, return true
  if (bobo::storage::exists(coverBmpPath.c_str())) {
    return true;
  }

  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    LOG_ERR("EBP", "Cannot generate cover BMP, cache not loaded");
    return false;
  }

  const auto coverImageHref = bookMetadataCache->coreMetadata.coverItemHref;
  if (coverImageHref.empty()) {
    LOG_ERR("EBP", "No known cover image");
    return false;
  }
  // A plain-text book's cover is an image file next to it on the SD card.
  if (plainText) return convertImageFileToCover(coverImageHref, coverBmpPath, cropped, originalThresholds);

  if (FsHelpers::hasJpgExtension(coverImageHref)) {
    LOG_DBG("EBP", "Generating BMP from JPG cover image (%s mode%s)", cropped ? "cropped" : "fit",
            originalThresholds ? ", original thresholds" : "");
    return convertCoverImage(*this, coverImageHref, getCachePath() + "/.cover.jpg", coverBmpPath,
                             "Failed to generate BMP from cover image", "Generated BMP from JPG cover image",
                             [&](bobo::storage::File& jpg, bobo::storage::File& bmp) {
                               return JpegToBmpConverter::jpegFileToBmpStream(jpg, bmp, cropped, originalThresholds);
                             });
  }

  if (FsHelpers::hasPngExtension(coverImageHref)) {
    LOG_DBG("EBP", "Generating BMP from PNG cover image (%s mode%s)", cropped ? "cropped" : "fit",
            originalThresholds ? ", original thresholds" : "");
    return convertCoverImage(*this, coverImageHref, getCachePath() + "/.cover.png", coverBmpPath,
                             "Failed to generate BMP from PNG cover image", "Generated BMP from PNG cover image",
                             [&](bobo::storage::File& png, bobo::storage::File& bmp) {
                               return PngToBmpConverter::pngFileToBmpStream(png, bmp, cropped, originalThresholds);
                             });
  }

  LOG_ERR("EBP", "Cover image is not a supported format, skipping");
  return false;
}

std::string Epub::getThumbBmpPath() const { return cachePath + "/thumb_[HEIGHT].bmp"; }
std::string Epub::getThumbBmpPath(int height) const { return cachePath + "/thumb_" + std::to_string(height) + ".bmp"; }

bool Epub::generateThumbBmp(int height) const {
  // Already generated, return true
  if (bobo::storage::exists(getThumbBmpPath(height).c_str())) {
    return true;
  }

  if (!bookMetadataCache || !bookMetadataCache->isLoaded()) {
    LOG_ERR("EBP", "Cannot generate thumb BMP, cache not loaded");
    return false;
  }

  return generateThumbBmpForCover(height, bookMetadataCache->coreMetadata.coverItemHref);
}

bool Epub::generateThumbBmpFromSource(int height) {
  const std::string path = getThumbBmpPath(height);
  if (bobo::storage::exists(path.c_str())) return true;
  return withCoverImage([&](const std::string& source) { return convertImageFileToThumb(source, path, height); });
}

bool Epub::withCoverImage(const std::function<bool(const std::string&)>& use) {
  setupCacheDir();
#if defined(ENABLE_CHINESE_VERSION)
  if (weread::installed() && !wereadBookId.empty()) {
    // Private reader descriptors omit artwork; reuse the original cached cover.
    const auto dir = WeReadStore::bookDirectory(wereadBookId.c_str());
    for (const char* name : {"/cover.source.jpg", "/cover.source.png"}) {
      const auto source = dir + name;
      if (!bobo::storage::exists(source.c_str())) continue;
      if (use(source)) return true;
    }
  }
#endif
  if (plainText) {
    const std::string cover = txt::findCompanionCover(filepath);
    return !cover.empty() && use(cover);
  }
  // Parser input and metadata outlive parsing but exceed the small task stack budget.
  auto metadata = makeUniqueNoThrow<BookMetadataCache::BookMetadata>();
  auto zip = makeUniqueNoThrow<ZipFile>(filepath);
  if (!metadata || !zip) {
    LOG_ERR("EBP", "OOM: cover metadata");
    return false;
  }
  if (!zip->open()) {
    LOG_ERR("EBP", "Could not open EPUB for cover metadata");
    return false;
  }
  size_t size = 0;
  if (!zip->getInflatedFileSize("META-INF/container.xml", &size) || size > 16u * 1024) return false;
  if (!parseContentOpf(*metadata, /*writeSpineEntries=*/false, /*metadataOnly=*/false, zip.get())) return false;
  zip.reset();
  const auto& href = metadata->coverItemHref;
  const bool jpg = FsHelpers::hasJpgExtension(href);
  if ((!jpg && !FsHelpers::hasPngExtension(href)) || !getItemSize(href, &size) || size > 32u * 1024 * 1024) return false;
  const std::string image = getCachePath() + (jpg ? "/.thumb.jpg" : "/.thumb.png");
  const bool ok = extractItemToFile(href, image) && use(image);
  bobo::storage::remove(image.c_str());
  return ok;
}

bool Epub::generateThumbBmpForCover(int height, const std::string& coverImageHref) const {
  if (coverImageHref.empty()) {
    LOG_DBG("EBP", "No known cover image for thumbnail");
    return false;
  }
  if (plainText) return convertImageFileToThumb(coverImageHref, getThumbBmpPath(height), height);

  // Use smaller target size for Continue Reading card (half of screen: 240x400)
  // Generate 1-bit BMP for fast home screen rendering (no gray passes needed)
  const int thumbTargetWidth = height * 0.6;
  const int thumbTargetHeight = height;

  if (FsHelpers::hasJpgExtension(coverImageHref)) {
    LOG_DBG("EBP", "Generating thumb BMP from JPG cover image");
    return convertCoverImage(*this, coverImageHref, getCachePath() + "/.cover.jpg", getThumbBmpPath(height),
                             "Failed to generate thumb BMP from JPG cover image",
                             "Generated thumb BMP from JPG cover image", [&](bobo::storage::File& jpg, bobo::storage::File& bmp) {
                               return JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(jpg, bmp, thumbTargetWidth,
                                                                                          thumbTargetHeight);
                             });
  }
  if (FsHelpers::hasPngExtension(coverImageHref)) {
    LOG_DBG("EBP", "Generating thumb BMP from PNG cover image");
    return convertCoverImage(*this, coverImageHref, getCachePath() + "/.cover.png", getThumbBmpPath(height),
                             "Failed to generate thumb BMP from PNG cover image",
                             "Generated thumb BMP from PNG cover image", [&](bobo::storage::File& png, bobo::storage::File& bmp) {
                               return PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(png, bmp, thumbTargetWidth,
                                                                                        thumbTargetHeight);
                             });
  }
  LOG_ERR("EBP", "Cover image is not a supported format, skipping thumbnail");

  // Write an empty bmp file to avoid generation attempts in the future
  bobo::storage::File thumbBmp;
  bobo::storage::openFileForWrite("EBP", getThumbBmpPath(height), thumbBmp);
  return false;
}
