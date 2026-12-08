#include "LocalCoverProducer.h"
#include "reading/WeReadBookPath.h"

#include <Bitmap.h>
#include <ComicPageDecoder.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <bobo/storage.h>
#include <Memory.h>
#include <SdPaths.h>

#include "ComicBooks.h"
#include "LibraryEvents.h"
#include "LocalShelfSource.h"

namespace covers {
namespace {
// Legacy thumbnails may extend beyond their nominal box on one axis. Read
// only the fixed 1-bit header, never allocate from values in the cache file.
bool complete(const std::string& path, int width = 0, int height = 0) {
  bobo::storage::File f = bobo::storage::open(path.c_str());
  BmpHeader h{};
  if (!f || f.read(&h, sizeof(h)) != sizeof(h)) return false;
  const auto& info = h.infoHeader;
  if (h.fileHeader.bfType != 0x4d42 || info.biSize != 40 || info.biPlanes != 1 || info.biBitCount != 1 ||
      info.biCompression != 0 || info.biWidth < 1 || info.biWidth > 4096 || info.biHeight == 0 ||
      info.biHeight < -4096 || info.biHeight > 4096 || h.fileHeader.bfOffBits < sizeof(h)) return false;
  const int rows = info.biHeight < 0 ? -info.biHeight : info.biHeight;
  const size_t payload = ((info.biWidth + 31u) / 32u) * 4u * rows;
  return (!width || (width == info.biWidth && height == rows)) &&
         static_cast<uint64_t>(h.fileHeader.bfOffBits) + payload <= f.fileSize64();
}
}  // namespace

bool validRequest(const Request& r) {
  return !r.bookPath.empty() && r.bookPath.front() == '/' && r.bookPath.size() <= 1024 &&
         r.width >= 1 && r.width <= 512 && r.height >= 1 && r.height <= 512;
}

std::string CoverJobs::pathFor(const Request& r) {
  if (!validRequest(r)) return {};
  // Never overwrite a usable legacy thumbnail: even the same nominal size
  // used to produce uncropped artwork with different pixel dimensions.
  // "cover3": the 2.6 cover levels (no dark stretch); S6's crushed "cover.WxH.bmp" files are not reused.
  return reading::bookCachePath(r.bookPath) + "/cover3." + std::to_string(r.width) + "x" + std::to_string(r.height) +
         ".bmp";
}

std::string CoverJobs::cachedPath(const Request& r) {
  if (!reading::bookPathAvailable(r.bookPath)) return {};
  const auto target = pathFor(r);
  if (target.empty()) return {};
  if (complete(target, r.width, r.height)) return target;
  auto legacy = reading::LocalShelfSource::coverPathFor(r.bookPath);
  return complete(legacy) ? legacy : std::string{};
}

bool buildLocal(const Request& r, const std::string& dest, const std::atomic<bool>& cancel) {
  if (cancel.load() || !validRequest(r) || dest.empty() || !reading::bookPathAvailable(r.bookPath)) return false;
  if (complete(dest, r.width, r.height)) return true;
  // An older already-correct image need not be decoded or duplicated on SD.
  if (dest == CoverJobs::pathFor(r) && complete(reading::LocalShelfSource::coverPathFor(r.bookPath), r.width, r.height))
    return true;
  const size_t slash = dest.rfind('/');
  if (slash == std::string::npos || !bobo::storage::ensureDirectoryExists(dest.substr(0, slash).c_str())) return false;
  if (reading::comics::looksLikeComic(r.bookPath)) return reading::comics::buildCover(r.bookPath, dest, r.width, r.height, &cancel);
  if (!FsHelpers::hasReflowableBookExtension(r.bookPath) || !bobo::storage::ensureDirectoryExists(sdpaths::kThumbnailWorkDir))
    return false;
  auto epub = makeUniqueNoThrow<Epub>(r.bookPath, sdpaths::kThumbnailWorkDir);
  return epub && epub->withCoverImage([&](const std::string& source) {
    return !cancel.load() && comic::writeImageThumb(source, dest, r.width, r.height, &cancel);
  });
}
}  // namespace covers
