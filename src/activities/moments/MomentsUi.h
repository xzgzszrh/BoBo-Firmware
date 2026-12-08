#pragma once

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <TrustedTime.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>

#include "ai/CapsuleQueue.h"
#include "components/themes/BaseTheme.h"
#include "moments/MomentStore.h"
#include "util/TimeUtils.h"

// Shared by the 瞬间 pages (MomentsActivity, MomentActivity).
namespace moments::ui {

// "今天 14:32", "11月9日 08:05", or 时间未知.
inline void formatWhen(const uint32_t startedAt, char* out, const size_t cap) {
  std::tm at{};
  if (!startedAt || !TimeUtils::getLocalDateTime(startedAt, at)) {
    snprintf(out, cap, "%s", tr(STR_MOMENT_NO_TIME));
    return;
  }
  std::tm today{};
  const int64_t now = trustedtime::trustedNow();
  if (now > 0 && TimeUtils::getLocalDateTime(static_cast<uint32_t>(now), today) && today.tm_year == at.tm_year &&
      today.tm_yday == at.tm_yday)
    snprintf(out, cap, tr(STR_MOMENT_TODAY_FMT), at.tm_hour, at.tm_min);
  else
    snprintf(out, cap, tr(STR_MOMENT_DATE_FMT), at.tm_mon + 1, at.tm_mday, at.tm_hour, at.tm_min);
}

// "旁白 0:12"
inline void formatNarration(const uint32_t ms, char* out, const size_t cap) {
  const unsigned seconds = (ms + 500) / 1000;
  snprintf(out, cap, tr(STR_MOMENT_NARRATION_FMT), seconds / 60, seconds % 60);
}

// The line under a moment's state, or nullptr (not sent).
inline const char* stateText(const State state) {
  switch (state) {
    case State::Sending:
      return tr(STR_MOMENT_WAITING);
    case State::Journaled:
      return tr(STR_MOMENT_DONE);
    case State::Failed:
      return tr(STR_MOMENT_FAILED);
    case State::Local:
      break;
  }
  return nullptr;
}

// Changes when the upload queue moves on (a scan, an upload starting or ending).
inline int queueMark() {
  return voice::capsule::pendingCount() * 64 + voice::capsule::pendingPhotos() * 2 +
         (voice::capsule::uploading() ? 1 : 0);
}

// A BMP file centred in `area`, scaled down to fit. False when it cannot be read.
inline bool drawBmpFile(const GfxRenderer& renderer, const std::string& path, const Rect& area) {
  if (!bobo::storage::exists(path.c_str())) return false;
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("MOMENT", path, file)) return false;
  Bitmap bitmap(file);
  if (bitmap.parseHeaders() != BmpReaderError::Ok || bitmap.getWidth() <= 0 || bitmap.getHeight() <= 0) return false;
  const float scale = std::min({1.0f, static_cast<float>(area.width) / bitmap.getWidth(),
                                static_cast<float>(area.height) / bitmap.getHeight()});
  const int w = static_cast<int>(bitmap.getWidth() * scale);
  const int h = static_cast<int>(bitmap.getHeight() * scale);
  return renderer.drawBitmap(bitmap, area.x + (area.width - w) / 2, area.y + (area.height - h) / 2, area.width,
                             area.height);
}

}  // namespace moments::ui
