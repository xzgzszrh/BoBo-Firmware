#pragma once

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <Memory.h>
#include <PngToBmpConverter.h>
#include <WeReadHttpClient.h>
#include <WeReadProtocol.h>
#include <WeReadStore.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>

#include "WeReadTouchGeometry.h"
#include "components/UiDensity.h"
#include "components/themes/BaseTheme.h"
#include "fontIds.h"

#include "apps/WeReadInstall.h"
#include "components/CoverService.h"
#include "components/RemoteCoverImage.h"

// Compatibility surface for WeRead screens and downloads. Generic local
// shelves do not include the WeRead protocol or its networking code.
namespace WeReadCoverUi {
using namespace ui::CoverService;
inline bool downloadCoverToBmp(const std::string& bookId, const std::string& rawCoverUrl, bool requireSource = false,
                               const std::atomic<bool>* cancelled = nullptr) {
  if (!weread::installed() || bookId.empty() || rawCoverUrl.empty()) return false;
  const std::string bookDir = WeReadStore::bookDirectory(bookId.c_str());
  char curUrl[512] = {};
  if (WeReadProtocol::normalizeCoverImageUrl(rawCoverUrl.c_str(), curUrl, sizeof(curUrl)) ==
      WeReadProtocol::ImageType::None) {
    if (strncmp(rawCoverUrl.c_str(), "http", 4) == 0) {
      strncpy(curUrl, rawCoverUrl.c_str(), sizeof(curUrl) - 1);
    } else {
      return false;
    }
  }

  return WeReadStore::ensureRoot() && ui::CoverService::downloadImage(bookDir, curUrl, requireSource, cancelled);
}
}  // namespace WeReadCoverUi
