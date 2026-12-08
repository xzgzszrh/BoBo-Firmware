#include "FontDownloadJob.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <CryptoPsa.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <bobo/net_http.h>

#include <cstdio>
#include <cstring>
#include <memory>

#include "FontInstaller.h"
#include "FontSource.h"
#include <bobo/net.h>
#include "SdCardFontSystem.h"
#include "activities/RenderLock.h"
#include <bobo/net_download.h>
#include <bobo/sys.h>
namespace {
// Room the card keeps beyond the staged files (directory entries, name.txt,
// metrics.txt, LICENSE.txt, FAT cluster rounding of a few files).
constexpr uint64_t kSpareBytes = 256 * 1024;
constexpr int kHttpTimeoutMs = 60000;

using Failure = FontDownloadJob::Failure;

std::string mb(const uint32_t bytes) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  return buf;
}

// Only a TrueType sfnt or a .cpfont may land on the card: the FreeType build
// has no CFF driver, so an 'OTTO' file would download fine and never load.
bool acceptableHead(const uint8_t* head) {
  static const uint8_t kTrueType[4] = {0x00, 0x01, 0x00, 0x00};
  return memcmp(head, kTrueType, 4) == 0 || memcmp(head, "true", 4) == 0 || memcmp(head, "CPFO", 4) == 0;
}

bool tlsHeapAvailable() {
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // SiFli: mbedTLS takes all its memory from PSRAM (bobo-sifli app/net/tls_sifli.cpp), so the floor is PSRAM's.
  if (bobo::sys::free_psram() >= bobo::net::Downloader::MIN_TLS_FREE_HEAP &&
      bobo::sys::max_alloc_psram() >= bobo::net::Downloader::MIN_TLS_MAX_ALLOC) {
    return true;
  }
  LOG_ERR("FONT", "Low PSRAM for a font file (%u free, %u max block)", bobo::sys::free_psram(),
          bobo::sys::max_alloc_psram());
  return false;
#else
  if (bobo::sys::free_heap() >= bobo::net::Downloader::MIN_TLS_FREE_HEAP &&
      bobo::sys::max_alloc_heap() >= bobo::net::Downloader::MIN_TLS_MAX_ALLOC) {
    return true;
  }
  LOG_ERR("FONT", "Low heap for a font file (%u free, %u max block)", bobo::sys::free_heap(), bobo::sys::max_alloc_heap());
  return false;
#endif
}

Failure downloadFile(GfxRenderer& renderer, const FontCatalogEntry& entry, const FontCatalogFile& file,
                     const char* destPath, uint32_t doneBefore, uint8_t shaOut[32],
                     const FontDownloadJob::Hooks& hooks) {
  // Each file is its own TLS session, so the floor is checked per file.
  if (hooks.releaseCaches) {
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  }
  if (!tlsHeapAvailable()) return Failure::Memory;

  bobo::storage::File out;
  if (!bobo::storage::openFileForWrite("FONT", destPath, out)) return Failure::SdCard;

  // The hash and the format check run on the bytes as they arrive: no second
  // pass over the file, and a CFF font stops after its first chunk.
  auto sha = std::make_unique<crypto::Sha256>();
  uint32_t got = 0;
  uint8_t head[4] = {};
  bool badFormat = false;
  bool writeFailed = false;
  bobo::net::FetchSink sink;
  sink.write = [&](const uint8_t* data, const size_t len) {
    for (size_t i = 0; got + i < sizeof(head) && i < len; ++i) head[got + i] = data[i];
    if (got < sizeof(head) && got + len >= sizeof(head) && !acceptableHead(head)) {
      badFormat = true;
      return false;
    }
    if (out.write(data, len) != len) {
      writeFailed = true;
      return false;
    }
    sha->update(data, len);
    got += static_cast<uint32_t>(len);
    return true;
  };
  // The server ignored a Range request and restarts the body: reopening for
  // write truncates, and the hash restarts with it.
  sink.rewind = [&] {
    out.close();
    got = 0;
    sha = std::make_unique<crypto::Sha256>();
    return bobo::storage::openFileForWrite("FONT", destPath, out);
  };
  sink.progress = [&](const size_t bytes, size_t) {
    if (hooks.progress) hooks.progress(doneBefore + static_cast<uint32_t>(bytes), entry.totalSize);
  };

  const std::string url = entry.baseUrl + file.name;
  bobo::net::FetchResult result;
  {
    bobo::net::Transfer transfer;
    bobo::net::FetchOptions options;  // https redirect targets stay https
    result = bobo::net::fetch(
        url, options,
        [](bobo::net::HttpClient& http, bool) {
          http.setTimeout(kHttpTimeoutMs);
          http.setCABundle();
          http.setUserAgent("BoBo-ESP32-" CROSSPOINT_VERSION);
        },
        sink, [&hooks] { return hooks.cancelled && hooks.cancelled(); });
  }
  if (out.isOpen()) out.close();

  if (result.aborted) return Failure::Cancelled;
  if (badFormat) {
    LOG_ERR("FONT", "%s is not TrueType (head %02x%02x%02x%02x)", file.name.c_str(), head[0], head[1], head[2],
            head[3]);
    return Failure::Format;
  }
  if (writeFailed || result.stopped) {
    const uint64_t free = bobo::storage::freeBytes();
    return free != 0 && free < file.size ? Failure::CardFull : Failure::SdCard;
  }
  if (result.status < 200 || result.status >= 300 || !result.complete) {
    LOG_ERR("FONT", "Download of %s failed: status %d, %u bytes", file.name.c_str(), result.status, got);
    return Failure::Network;
  }
  if (!sha->finish(shaOut)) return Failure::Memory;
  if (file.size != 0 && got != file.size) {
    LOG_ERR("FONT", "Size mismatch for %s: %u bytes, expected %u", file.name.c_str(), got, file.size);
    return Failure::Checksum;
  }
  if (memcmp(shaOut, file.sha256, 32) != 0) {
    char hex[65];
    formatSha256Hex(shaOut, hex);
    LOG_ERR("FONT", "SHA-256 mismatch for %s: got %s", file.name.c_str(), hex);
    return Failure::Checksum;
  }
  LOG_INF("FONT", "Downloaded %s (%u bytes, sha256 verified)", file.name.c_str(), got);
  return Failure::None;
}

// The licence text next to the font. Not fatal: the font is usable without it,
// and the library page shows the licence name and the cloud keeps the text.
void downloadLicense(const FontCatalogEntry& entry, const char* stagingDir) {
  if (!cloudlinks::absoluteHttps(entry.licenseUrl)) return;
  if (!tlsHeapAvailable()) return;
  char path[192];
  snprintf(path, sizeof(path), "%s/%s", stagingDir, FontInstaller::LICENSE_FILE);
  const auto result = bobo::net::Downloader::downloadToFile(entry.licenseUrl, path, nullptr);
  if (result != bobo::net::Downloader::OK) LOG_ERR("FONT", "Licence text for %s not saved (%d)", entry.family.c_str(), result);
}
}  // namespace

const char* FontDownloadJob::failureText(const Failure failure, char* buf, const size_t len, const uint32_t needBytes) {
  switch (failure) {
    case Failure::Network:
      return tr(STR_FONT3_ERR_NETWORK);
    case Failure::CardFull:
      snprintf(buf, len, tr(STR_FONT3_ERR_STORAGE), mb(needBytes).c_str());
      return buf;
    case Failure::Format:
      return tr(STR_FONT3_ERR_FORMAT);
    case Failure::Checksum:
      return tr(STR_FONT3_ERR_CHECKSUM);
    case Failure::Memory:
      return tr(STR_FONT3_ERR_MEMORY);
    case Failure::SdCard:
      return tr(STR_FONT3_ERR_SD);
    case Failure::None:
    case Failure::Cancelled:
      break;
  }
  return "";
}

FontDownloadJob::Failure FontDownloadJob::download(GfxRenderer& renderer, const FontCatalogEntry& entry,
                                                   const Mode mode, const Hooks& hooks) {
  if (!fontsource::usableBase(entry.baseUrl)) return Failure::Network;
  if (entry.files.empty()) return Failure::Format;
  FontInstaller installer(sdFontSystem.registry());
  const char* family = entry.family.c_str();
  const bool add = mode == Mode::Add;

  const uint64_t free = bobo::storage::freeBytes();
  if (free != 0 && free < entry.totalSize + kSpareBytes) {
    LOG_ERR("FONT", "SD card full: %llu free, %u needed", static_cast<unsigned long long>(free), entry.totalSize);
    return Failure::CardFull;
  }
  if (!(add ? installer.beginUpload(family) : installer.beginStaging(family))) return Failure::SdCard;

  char stagingDir[160] = {};
  FontInstaller::buildStagingPath(family, "", stagingDir, sizeof(stagingDir));
  const size_t n = strlen(stagingDir);
  if (n > 0 && stagingDir[n - 1] == '/') stagingDir[n - 1] = '\0';

  Failure failure = Failure::None;
  uint32_t done = 0;
  for (size_t i = 0; failure == Failure::None && i < entry.files.size(); ++i) {
    const auto& file = entry.files[i];
    if (!FontInstaller::isValidFontFilename(file.name.c_str())) {
      LOG_ERR("FONT", "Manifest names an invalid file: %s", file.name.c_str());
      failure = Failure::Format;
      break;
    }
    char dest[192];
    if (add) {
      FontInstaller::buildUploadPath(family, file.name.c_str(), dest, sizeof(dest));
    } else {
      FontInstaller::buildStagingPath(family, file.name.c_str(), dest, sizeof(dest));
    }
    uint8_t sha[32];
    failure = downloadFile(renderer, entry, file, dest, done, sha, hooks);
    if (failure == Failure::None) {
      done += file.size;
      // Add: commitUpload() records the hash (== the manifest's) as it moves the file.
      if (!add) FontInstaller::setReceipt(stagingDir, file.name.c_str(), sha);
    }
  }
  if (failure == Failure::None && !add) downloadLicense(entry, stagingDir);
  return failure;
}

FontDownloadJob::Failure FontDownloadJob::commit(GfxRenderer& renderer, const FontCatalogEntry& entry,
                                                 const Mode mode) {
  FontInstaller installer(sdFontSystem.registry());
  const char* family = entry.family.c_str();
  const char* label = entry.displayName.empty() ? nullptr : entry.displayName.c_str();
  Failure failure = Failure::None;
  {
    RenderLock lock;  // the reader / Latin chain / system fallback may be streaming the installed copy
    sdFontSystem.releaseFamily(family, renderer);
  }
  if (mode == Mode::Add) {
    for (const auto& file : entry.files) {
      if (!installer.commitUpload(family, file.name.c_str(), file.sha256, label)) {
        failure = Failure::SdCard;
        break;
      }
      LOG_INF("FONT", "Installed %s into %s", file.name.c_str(), family);
    }
    installer.abortUpload(family);
  } else {
    if (!installer.commitStaging(family, label)) failure = Failure::SdCard;
    if (failure != Failure::None) installer.abortStaging(family);
  }
  installer.refreshRegistry();
  {
    // The UI's per-glyph fallback to the system font returns at once, not at the next book.
    RenderLock lock;
    sdFontSystem.refreshSystemFallback(renderer);
  }
  return failure;
}

void FontDownloadJob::abort(const FontCatalogEntry& entry, const Mode mode) {
  FontInstaller installer(sdFontSystem.registry());
  if (mode == Mode::Add) {
    installer.abortUpload(entry.family.c_str());
  } else {
    installer.abortStaging(entry.family.c_str());
  }
}

FontDownloadJob::Failure FontDownloadJob::run(GfxRenderer& renderer, const FontCatalogEntry& entry,
                                              const Hooks& hooks) {
  Failure failure = download(renderer, entry, Mode::Replace, hooks);
  if (failure == Failure::None) {
    if (hooks.installing) hooks.installing();
    failure = commit(renderer, entry, Mode::Replace);
  } else {
    abort(entry, Mode::Replace);
    FontInstaller(sdFontSystem.registry()).refreshRegistry();
  }
  return failure;
}
