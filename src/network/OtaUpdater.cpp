#include "OtaUpdater.h"

// clang-format off
// HttpDownloader.h pulls Arduino/SdFat, whose macros collide with lwip's
// ip4_addr.h unless seen first. Pin this order; clang-format would otherwise sort
// the local header last and break the build.
#include <bobo/net_download.h>
#include <Logging.h>
#include <bobo/ota.h>
// clang-format on

#include <algorithm>
#include <cstring>
#include <string>

#include <CryptoPsa.h>

#include "BoBoCloud.h"
#include "FirmwareBoardTag.h"
#include "FirmwareFlasher.h"

void OtaUpdater::loadCloudRelease(const bobocloud::UpdateInfo& info) {
  cloudReleaseId = info.releaseId;
  cloudSha256 = info.sha256;
  cloudBuild = info.build;
  latestVersion = info.version + " (" + std::to_string(info.build) + ")";
  otaUrl = info.url;
  totalSize = info.size;
  processedSize = 0;
  updateAvailable = !info.url.empty() && info.size > 0;
}

OtaUpdater::OtaUpdaterError OtaUpdater::installUpdate(const bobocloud::UpdateInfo& info, const bool explicitRelease,
                                                      ProgressCallback onProgress, void* ctx) {
  loadCloudRelease(info);
  if (!updateAvailable) return NO_UPDATE;
  LOG_INF("OTA", "Installing cloud release %s (%s, current build %d)", latestVersion.c_str(),
          explicitRelease ? "explicit" : "update", bobocloud::firmwareBuild());
  // The server already decided this release is installable for this device
  // (build number, targeting, rollout; explicit picks may be older builds).
  return installLoaded(onProgress, ctx);
}

OtaUpdater::OtaUpdaterError OtaUpdater::installLoaded(ProgressCallback onProgress, void* ctx) {
  // 云端发布：下载期间暂停后台上报，并把进度 / 结果回报给服务器（发布页统计成功率）。
  struct BusyGuard {
    ~BusyGuard() { bobocloud::setBusy(false); }
  } busyGuard;
  bobocloud::reportOta(cloudReleaseId, "downloading", cloudBuild);
  bobocloud::setBusy(true);
  const auto fail = [this](const OtaUpdaterError error, const char* why) {
    bobocloud::setBusy(false);
    bobocloud::reportOta(cloudReleaseId, "failed", cloudBuild, why);
    return error;
  };
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // SiFli: a slot image has no ESP image checksum; the server's SHA-256 of the app image is the proof of the whole
  // image, so a release without one is not installed.
  if (cloudSha256.size() != 64) {
    LOG_ERR("OTA", "release has no sha256");
    return fail(INTERNAL_UPDATE_ERROR, "no sha256");
  }
#endif

  // esp_https_ota is hardwired to esp-tls/mbedTLS, whose precompiled build on this
  // package can't negotiate TLS 1.3 (see SecureClient.h). Drive the OTA partition
  // ourselves and stream the firmware through HttpDownloader, which runs over
  // wolfSSL when FREEINK_NET_WOLFSSL is set, reusing its redirect handling for the
  // GitHub -> CDN hop.
  const bobo::ota::Partition* updatePartition = bobo::ota::nextPartition();
  if (!updatePartition) {
    LOG_ERR("OTA", "No OTA partition available");
    return fail(INTERNAL_UPDATE_ERROR, "no ota partition");
  }

  bobo::ota::Handle otaHandle = 0;
  bobo::ota::Error esp_err = bobo::ota::beginWrite(updatePartition, bobo::ota::kSizeUnknown, &otaHandle);
  if (esp_err != bobo::ota::kOk) {
    LOG_ERR("OTA", "esp_ota_begin failed: %s", bobo::ota::errorName(esp_err));
    return fail(INTERNAL_UPDATE_ERROR, "esp_ota_begin failed");
  }

  // 边下载边算 sha256，写入前与服务器给的值比对。
  crypto::Sha256 sha;

  processedSize = 0;
  int lastReportedPct = -1;
  bool flashOk = true;
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // A SiFli slot image is one raw XIP region linked at slot A (bobo-sifli tools/make_slot_image.py), with no ESP image
  // header: its vector table (initial SP in SRAM, Thumb reset handler inside slot A) stands in for the chip id.
  uint8_t hdr[8];
#else
  // The image streams in chunks; only the first bytes carry the header. Buffer
  // the first 14 bytes so we can read chip_id (esp_image_header_t offset 12)
  // and reject a wrong-MCU image before it overwrites the OTA partition.
  uint8_t hdr[14];
#endif
  size_t hdrLen = 0;
  bool wrongChip = false;
  // All S3 boards share a chip_id, so also scan the stream for the embedded
  // board tag (FirmwareBoardTag.h). An untagged image passes; a tag naming a
  // different board aborts the download. The wrong image may partially land in
  // the inactive OTA slot, but esp_ota_abort() below means it never becomes
  // the boot target.
  board_tag::Scanner tagScanner;
  const bool fetchOk = bobo::net::Downloader::fetchUrl(otaUrl, [&](const uint8_t* data, size_t len) {
    if (hdrLen < sizeof(hdr)) {
      const size_t take = std::min(len, sizeof(hdr) - hdrLen);
      std::memcpy(hdr + hdrLen, data, take);
      hdrLen += take;
      if (hdrLen == sizeof(hdr)) {
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
        constexpr uint32_t kSlotA = 0x12040000u, kSlotSize = 0x7C0000u;
        uint32_t sp, pc;
        std::memcpy(&sp, hdr, sizeof(sp));
        std::memcpy(&pc, hdr + 4, sizeof(pc));
        if (sp < 0x20000000u || sp > 0x20100000u || !(pc & 1u) || pc < kSlotA || pc >= kSlotA + kSlotSize) {
          LOG_ERR("OTA", "not a SiFli slot image: sp=0x%08lX pc=0x%08lX", static_cast<unsigned long>(sp),
                  static_cast<unsigned long>(pc));
          wrongChip = true;
          return false;  // abort the transfer
        }
#else
        uint16_t imageChip;
        std::memcpy(&imageChip, hdr + 12, sizeof(imageChip));
        const uint16_t deviceChip = firmware_flash::runningPartitionChipId();
        if (deviceChip != 0xFFFF && imageChip != deviceChip) {
          LOG_ERR("OTA", "wrong chip: image=0x%04X device=0x%04X", imageChip, deviceChip);
          wrongChip = true;
          return false;  // abort the transfer
        }
#endif
      }
    }
    tagScanner.feed(data, len);
    if (tagScanner.mismatch()) {
      LOG_ERR("OTA", "wrong board: image=%s device=%.*s", tagScanner.foundName(),
              static_cast<int>(board_tag::boardNameLen()), board_tag::boardName());
      return false;  // abort the transfer
    }
    if (bobo::ota::writeData(otaHandle, data, len) != bobo::ota::kOk) {
      flashOk = false;
      return false;  // abort the transfer
    }
    sha.update(data, len);
    processedSize += len;
    // Fire the callback only on whole-percent change. Per-chunk updates wake the
    // render task, whose framebuffer work contends with TLS on the internal arena,
    // and e-ink can't repaint faster than a percent tick anyway.
    if (onProgress && totalSize > 0) {
      const int pct = static_cast<int>(static_cast<uint64_t>(processedSize) * 100 / totalSize);
      if (pct != lastReportedPct) {
        lastReportedPct = pct;
        onProgress(ctx);
      }
    }
    return true;
  });

  if (wrongChip || tagScanner.mismatch()) {
    LOG_ERR("OTA", "Firmware install aborted: wrong device");
    bobo::ota::abortWrite(otaHandle);
    return fail(WRONG_DEVICE_ERROR, "wrong device");
  }

  if (!fetchOk || !flashOk) {
    LOG_ERR("OTA", "Firmware install failed (%s)", flashOk ? "download" : "flash write");
    bobo::ota::abortWrite(otaHandle);
    return fail(flashOk ? HTTP_ERROR : INTERNAL_UPDATE_ERROR, flashOk ? "download failed" : "flash write failed");
  }

  if (!cloudSha256.empty()) {
    uint8_t digest[crypto::SHA256_SIZE] = {};
    const bool hashed = sha.finish(digest);
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    if (!hashed || cloudSha256 != hex) {
      LOG_ERR("OTA", "sha256 mismatch: got %s expected %s", hex, cloudSha256.c_str());
      bobo::ota::abortWrite(otaHandle);
      return fail(INTERNAL_UPDATE_ERROR, "sha256 mismatch");
    }
  }

  esp_err = bobo::ota::endWrite(otaHandle);  // verifies the written image
  if (esp_err != bobo::ota::kOk) {
    LOG_ERR("OTA", "esp_ota_end failed: %s", bobo::ota::errorName(esp_err));
    return fail(INTERNAL_UPDATE_ERROR, "image verify failed");
  }

  esp_err = bobo::ota::setBootPartition(updatePartition);
  if (esp_err != bobo::ota::kOk) {
    LOG_ERR("OTA", "esp_ota_set_boot_partition failed: %s", bobo::ota::errorName(esp_err));
    return fail(INTERNAL_UPDATE_ERROR, "set boot partition failed");
  }

  LOG_INF("OTA", "Update completed");
  bobocloud::setBusy(false);
  bobocloud::reportOta(cloudReleaseId, "installed", cloudBuild);
  return OK;
}
