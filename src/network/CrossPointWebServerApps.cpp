// App package routes: the upload page of 应用商店 › 导入 (apps/AppImport.h).
// Packages land in sdpaths::kAppImportDir; installing one takes a tap on the
// device, so a page on the local network can add packages but never install.
#include <ArduinoJson.h>
#include <BoardConfig.h>
#include <bobo/storage.h>
#include <Logging.h>
#include <SdPaths.h>
#include <bobo/net_wifi.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "CrossPointWebServer.h"
#include "CrossPointWebServerInternal.h"
#include "apps/AppImport.h"
#include "apps/AppRegistry.h"
#include "html/AppsPageHtml.generated.h"
#include "util/TaskWatchdog.h"

using namespace webserver;

namespace {
constexpr size_t kUploadBuffer = 4096;

const char* uploadMessage(const std::string& code) {
  if (code == "name") return "Only .zip files named with letters, digits, . _ - (at most 64 characters)";
  if (code == "size") return "The package is larger than 2 MB (the store's limit)";
  if (code == "memory") return "Out of memory";
  if (code == "aborted") return "Upload aborted";
  return "Could not write the package to the SD card";
}

void packageJson(JsonObject out, const apps::import::Package& pkg, const std::vector<apps::AppInfo>& installed) {
  out["file"] = pkg.file;
  out["zip"] = pkg.zip;
  out["id"] = pkg.id;
  out["name"] = pkg.name;
  out["version"] = pkg.version;
  out["api"] = pkg.api;
  out["elfApi"] = pkg.elfApi;
  out["size"] = pkg.packageBytes;
  out["installSize"] = pkg.installBytes;
  out["ok"] = pkg.ok();
  JsonArray problems = out["problems"].to<JsonArray>();
  for (const auto& p : pkg.problems) problems.add(p);
  for (const auto& app : installed)
    if (app.id == pkg.id) out["installed"] = app.version;
}
}  // namespace

void CrossPointWebServer::registerAppImportRoutes() {
  server->on("/apps", HTTP_GET, [this] { handleAppsPage(); });
  server->on("/api/apps/import", HTTP_GET, [this] { handleAppImportList(); });
  server->on("/api/apps/import", HTTP_POST, [this] { handleAppImportUpload(); },
             [this] { handleAppImportUploadData(); });
  server->on("/api/apps/import/delete", HTTP_POST, [this] { handleAppImportDelete(); });
}

void CrossPointWebServer::handleAppsPage() const {
  sendStaticContent(server.get(), AppsPageHtml, sizeof(AppsPageHtml), AppsPageHtmlETag, "text/html");
}

void CrossPointWebServer::handleAppImportList() const {
  JsonDocument doc;
  doc["folder"] = sdpaths::kAppImportDir;
  doc["board"] = BoardConfig::ACTIVE.name;
  doc["api"] = apps::kApiLevel;
  doc["maxBytes"] = apps::import::kMaxPackageBytes;
  const auto installed = apps::scanInstalled();
  JsonArray list = doc["packages"].to<JsonArray>();
  for (const auto& pkg : apps::import::scan()) {
    packageJson(list.add<JsonObject>(), pkg, installed);
    resetTaskWatchdogIfSubscribed();
  }
  sendJson(doc);
}

void CrossPointWebServer::handleAppImportUploadData() {
  resetTaskWatchdogIfSubscribed();
  const HTTPUpload& up = server->upload();
  AppUploadState& st = appUpload;
  const auto flush = [&st]() {
    if (st.bufferPos == 0 || !st.file) return true;
    const bool ok = st.file.write(st.buffer.get(), st.bufferPos) == st.bufferPos;
    st.bufferPos = 0;
    return ok;
  };
  const auto drop = [&st]() {
    if (st.file) st.file.close();
    if (!st.part.empty()) bobo::storage::remove(st.part.c_str());
    st.buffer.reset();
    st.bufferPos = 0;
  };

  if (up.status == UPLOAD_FILE_START) {
    drop();
    st.name = up.filename.c_str();
    st.part.clear();
    st.error.clear();
    st.bytes = 0;
    st.done = false;
    if (!apps::import::validPackageName(st.name.c_str())) {
      st.error = "name";
      return;
    }
    bobo::storage::ensureDirectoryExists(sdpaths::kAppImportDir);
    st.part = apps::import::packagePath(st.name.c_str()) + ".part";
    if (bobo::storage::exists(st.part.c_str())) bobo::storage::remove(st.part.c_str());
    st.buffer.reset(new (std::nothrow) uint8_t[kUploadBuffer]);
    if (!st.buffer) {
      st.error = "memory";
      return;
    }
    if (!bobo::storage::openFileForWrite("WEB", st.part, st.file)) {
      st.error = "sd";
      st.buffer.reset();
      return;
    }
    LOG_INF("WEB", "app package upload: %s", st.name.c_str());
  } else if (up.status == UPLOAD_FILE_WRITE) {
    if (dropUploadIfCancelled()) return;
    if (!st.file || !st.error.empty()) return;
    if (st.bytes + up.currentSize > apps::import::kMaxPackageBytes) {
      st.error = "size";
      drop();
      return;
    }
    const uint8_t* data = up.buf;
    size_t left = up.currentSize;
    while (left > 0) {
      const size_t n = std::min(left, kUploadBuffer - st.bufferPos);
      memcpy(st.buffer.get() + st.bufferPos, data, n);
      st.bufferPos += n;
      data += n;
      left -= n;
      if (st.bufferPos == kUploadBuffer && !flush()) {
        st.error = "sd";
        drop();
        return;
      }
    }
    st.bytes += up.currentSize;
  } else if (up.status == UPLOAD_FILE_END) {
    if (!st.file || !st.error.empty()) return;
    const bool flushed = flush();
    st.file.close();
    st.buffer.reset();
    const std::string dest = apps::import::packagePath(st.name.c_str());
    if (!flushed) {
      st.error = "sd";
      drop();
      return;
    }
    // A package of the same name is replaced: the usual rebuild-and-upload loop.
    if (bobo::storage::exists(dest.c_str())) bobo::storage::remove(dest.c_str());
    if (!bobo::storage::rename(st.part.c_str(), dest.c_str())) {
      st.error = "sd";
      drop();
      return;
    }
    st.done = true;
    LOG_INF("WEB", "app package %s: %u bytes", st.name.c_str(), static_cast<unsigned>(st.bytes));
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    st.error = "aborted";
    drop();
  }
}

void CrossPointWebServer::handleAppImportUpload() {
  JsonDocument doc;
  AppUploadState& st = appUpload;
  if (!st.done) {
    doc["ok"] = false;
    doc["error"] = st.error.empty() ? "upload" : st.error;
    doc["message"] = uploadMessage(st.error);
    std::string body;
    serializeJson(doc, body);
    server->send(400, "application/json", body.c_str());
    st = AppUploadState{};
    return;
  }
  ++appImportChanges_;
  apps::import::Package pkg;
  apps::import::inspect(apps::import::packagePath(st.name.c_str()), true, pkg);
  doc["ok"] = true;
  packageJson(doc["package"].to<JsonObject>(), pkg, apps::scanInstalled());
  st = AppUploadState{};
  sendJson(doc);
}

void CrossPointWebServer::handleAppImportDelete() {
  const String file = server->arg("file");
  if (!apps::import::validPackageName(file.c_str())) {
    server->send(400, "text/plain", "file: a .zip in the import folder");
    return;
  }
  const std::string path = apps::import::packagePath(file.c_str());
  if (!bobo::storage::exists(path.c_str()) || !bobo::storage::remove(path.c_str())) {
    server->send(404, "text/plain", "no such package");
    return;
  }
  ++appImportChanges_;
  JsonDocument doc;
  doc["ok"] = true;
  sendJson(doc);
}
