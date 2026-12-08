#pragma once

#include <string>

#include "BoBoCloud.h"

class OtaUpdater {
  bool updateAvailable = false;
  std::string latestVersion;
  std::string otaUrl;
  size_t processedSize = 0;
  size_t totalSize = 0;
  // BoBo 云端发布：由服务器决定是否可更新（按构建号、定向、灰度），下载后校验 sha256。
  std::string cloudReleaseId;
  std::string cloudSha256;
  int cloudBuild = 0;

 public:
  using ProgressCallback = void (*)(void* ctx);

  // Values are reported numerically (serial OTA_RELEASE); keep their order.
  enum OtaUpdaterError {
    OK = 0,
    NO_UPDATE,
    HTTP_ERROR,
    JSON_PARSE_ERROR,
    UPDATE_OLDER_ERROR,
    INTERNAL_UPDATE_ERROR,
    OOM_ERROR,
    WRONG_DEVICE_ERROR,
  };

  size_t getProcessedSize() const { return processedSize; }

  size_t getTotalSize() const { return totalSize; }

  OtaUpdater() = default;
  // Installs a specific cloud release (from bobocloud::checkUpdate or
  // bobocloud::fetchRelease). The server already decided it is installable;
  // explicitRelease = the user picked this build (history / rollback).
  OtaUpdaterError installUpdate(const bobocloud::UpdateInfo& info, bool explicitRelease,
                                ProgressCallback onProgress = nullptr, void* ctx = nullptr);

 private:
  void loadCloudRelease(const bobocloud::UpdateInfo& info);
  OtaUpdaterError installLoaded(ProgressCallback onProgress, void* ctx);
};
