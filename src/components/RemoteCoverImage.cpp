#include "RemoteCoverImage.h"

#include <bobo/storage.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadHttpClient.h>  // shared HTTPS transport, no account credentials
#include <WeReadStore.h>       // file naming / atomic replace only

#include <cstdio>
#include <cstring>
#include <strings.h>

#include "components/CoverService.h"

namespace ui::CoverService {
bool downloadImage(const std::string& bookDir, const std::string& url, bool requireSource,
                   const std::atomic<bool>* cancelled, bool refresh) {
  const std::string bmpPath = WeReadStore::coverPath(bookDir);
  const bool hasThumb = bobo::storage::exists(bmpPath.c_str());
  if (!refresh && hasThumb && (!requireSource || bobo::storage::exists((bookDir + "/cover.source.jpg").c_str()) ||
                   bobo::storage::exists((bookDir + "/cover.source.png").c_str())))
    return true;
  // A retained source satisfies both the thumbnail and requireSource.
  if (!refresh && !hasThumb && restoreCoverFromSource(bookDir)) return true;
  if (cancelled && cancelled->load()) return false;

  char curUrl[512] = {};
  if (url.empty() || url.size() >= sizeof(curUrl)) return false;
  memcpy(curUrl, url.c_str(), url.size() + 1);
  // Ensure https
  if (strncmp(curUrl, "http://", 7) == 0) {
    char temp[512];
    snprintf(temp, sizeof(temp), "https://%s", curUrl + 7);
    strncpy(curUrl, temp, sizeof(curUrl) - 1);
  }

  if (!bobo::storage::ensureDirectoryExists(bookDir.c_str())) {
    return false;
  }

  const std::string tempImgPath = bookDir + "/temp_cover.img";
  bool downloadSuccess = false;

  auto rxBuf = makeUniqueNoThrow<uint8_t[]>(4096);
  if (!rxBuf) return false;

  // Last response's Content-Type, for the log line when a cover is rejected.
  char contentType[48] = {};
  for (int redirectCount = 0; redirectCount < 4; ++redirectCount) {
    if (cancelled && cancelled->load()) {
      bobo::storage::remove(tempImgPath.c_str());
      return false;
    }
    contentType[0] = '\0';
    bobo::storage::File fImg;
    if (!bobo::storage::openFileForWrite("WR", tempImgPath, fImg)) return false;

    WeReadHttpClient::Session session;
    WeReadHttpClient::RequestOptions opts;
    static constexpr WeReadHttpClient::Header kImageHeaders[] = {{"Accept", WeReadHttpClient::kImageAccept}};
    opts.method = "GET";
    opts.headers = kImageHeaders;
    opts.headerCount = 1;
    opts.timeoutMs = 8000;
    opts.readBuffer = rxBuf.get();
    opts.readBufferSize = 4096;

    bool writeOk = true;
    size_t totalBytes = 0;
    auto onData = [&fImg, &writeOk, &totalBytes, cancelled](const uint8_t* data, size_t len) -> bool {
      if ((cancelled && cancelled->load()) || totalBytes + len > 4 * 1024 * 1024) {
        writeOk = false;
        return false;
      }
      if (fImg.write(data, len) != len) {
        writeOk = false;
        return false;
      }
      totalBytes += len;
      return true;
    };

    std::string redirectLocation;
    auto onHeader = [&redirectLocation, &contentType](const char* name, const char* value) {
      if (name && strcasecmp(name, "Location") == 0 && value) {
        redirectLocation = value;
      } else if (name && strcasecmp(name, "Content-Type") == 0 && value) {
        snprintf(contentType, sizeof(contentType), "%s", value);
      }
    };

    int httpStatus = 0;
    const auto res = WeReadHttpClient::request(session, curUrl, opts, onData, onHeader, httpStatus);
    fImg.close();

    if (res != WeReadHttpClient::Result::Ok || !writeOk) {
      bobo::storage::remove(tempImgPath.c_str());
      return false;
    }

    if ((httpStatus == 301 || httpStatus == 302 || httpStatus == 303 || httpStatus == 307) &&
        !redirectLocation.empty()) {
      bobo::storage::remove(tempImgPath.c_str());
      if (strncmp(redirectLocation.c_str(), "http", 4) == 0) {
        strncpy(curUrl, redirectLocation.c_str(), sizeof(curUrl) - 1);
      } else if (redirectLocation[0] == '/') {
        char host[128];
        if (WeReadHttpClient::extractHttpsHost(curUrl, host, sizeof(host))) {
          snprintf(curUrl, sizeof(curUrl), "https://%s%s", host, redirectLocation.c_str());
        } else {
          return false;
        }
      }
      // Re-ensure https if redirect gave http
      if (strncmp(curUrl, "http://", 7) == 0) {
        char temp[512];
        snprintf(temp, sizeof(temp), "https://%s", curUrl + 7);
        strncpy(curUrl, temp, sizeof(curUrl) - 1);
      }
      continue;
    }

    if (httpStatus == 200 && totalBytes > 200) {
      downloadSuccess = true;
      break;
    } else {
      LOG_INF("WR_COVER", "cover skipped: status=%d type=%s bytes=%u", httpStatus, contentType[0] ? contentType : "-",
              static_cast<unsigned>(totalBytes));
      bobo::storage::remove(tempImgPath.c_str());
      return false;
    }
  }

  if (!downloadSuccess) {
    bobo::storage::remove(tempImgPath.c_str());
    return false;
  }

  // Detect image type via magic bytes
  bobo::storage::File checkImg;
  bool isJpeg = false;
  bool isPng = false;
  if (bobo::storage::openFileForRead("WR", tempImgPath, checkImg)) {
    uint8_t magic[4] = {};
    const size_t bytes = checkImg.read(magic, 4);
    if (bytes >= 2 && magic[0] == 0xFF && magic[1] == 0xD8) {
      isJpeg = true;
    } else if (bytes >= 4 && magic[0] == 0x89 && magic[1] == 'P' && magic[2] == 'N' && magic[3] == 'G') {
      isPng = true;
    } else {
      LOG_INF("WR_COVER", "cover skipped: status=200 type=%s head=%02x%02x%02x%02x", contentType[0] ? contentType : "-",
              magic[0], magic[1], magic[2], magic[3]);
    }
    checkImg.close();
  } else {
    bobo::storage::remove(tempImgPath.c_str());
    return false;
  }

  if (!isJpeg && !isPng) {
    bobo::storage::remove(tempImgPath.c_str());
    return false;
  }

  const std::string sourcePath = bookDir + (isJpeg ? "/cover.source.jpg" : "/cover.source.png");
  if (!refresh && hasThumb) return WeReadStore::atomicReplace(tempImgPath, sourcePath);

  if (!writeCoverThumb(tempImgPath, isJpeg, bookDir)) {
    bobo::storage::remove(tempImgPath.c_str());
    return false;
  }
  // Retain the source for larger home/lock-screen thumbnails and later
  // thumbnail sizes, both generated on demand.
  return WeReadStore::atomicReplace(tempImgPath, sourcePath);
}

}  // namespace ui::CoverService
