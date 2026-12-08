#pragma once

#include <ArduinoJson.h>
#include <CryptoPsa.h>
#include <bobo/storage.h>
#include <WebServer.h>
#include <WebSocketsServer.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <Arduino.h>
// Structure to hold file information
struct FileInfo {
  String name;
  size_t size;
  bool isEpub;
  bool isDirectory;
};

class CrossPointWebServer {
 public:
  struct WsUploadStatus {
    bool inProgress = false;
    size_t received = 0;
    size_t total = 0;
    std::string filename;
    std::string lastCompleteName;
    size_t lastCompleteSize = 0;
    unsigned long lastCompleteAt = 0;
  };

  // Used by POST upload handler
  struct UploadState {
    bobo::storage::File file;
    String fileName;
    String path = "/";
    size_t size = 0;
    bool success = false;
    String error = "";

    // Upload write buffer - batches small writes into larger SD card operations
    // 4KB is a good balance: large enough to reduce syscall overhead, small enough
    // to keep individual write times short and avoid watchdog issues
    static constexpr size_t UPLOAD_BUFFER_SIZE = 4096;  // 4KB buffer
    std::unique_ptr<uint8_t[]> buffer;
    size_t bufferPos = 0;
  } upload;

  // Full: the 传输 screen (files, settings, fonts, Wi-Fi, WebDAV, the app
  // upload page). AppImport: only the app upload page and its API, for
  // 应用商店 › 导入 (no file manager, no WebDAV, no WebSocket).
  enum class Mode : uint8_t { Full, AppImport };

  CrossPointWebServer();
  ~CrossPointWebServer();

  // Start the web server (call after WiFi is connected)
  void begin(Mode mode = Mode::Full);

  // Bumped when an app package was uploaded to or deleted from the import
  // folder (sdpaths::kAppImportDir): the import list on the device is stale.
  uint32_t appImportChanges() const { return appImportChanges_; }

  // Stop the web server
  void stop();

  // Call this periodically to handle client requests
  void handleClient();

  // Check if server is running
  bool isRunning() const { return running; }

  WsUploadStatus getWsUploadStatus() const;

  // An HTTP upload holds handleClient() until its body is read, so this is polled on each chunk.
  // Returning true drops the client: the upload aborts and its partial file is removed.
  void setUploadCancelCheck(std::function<bool()> check) { uploadCancelCheck = std::move(check); }

 private:
  std::unique_ptr<WebServer> server = nullptr;
  std::unique_ptr<WebSocketsServer> wsServer = nullptr;
  bool running = false;
  bool apMode = false;  // true when running in AP mode, false for STA mode
  uint16_t port = 80;
  uint16_t wsPort = 81;  // WebSocket port
  std::function<bool()> uploadCancelCheck;
  bool dropUploadIfCancelled() const;

  // WebSocket upload state
  void onWebSocketEvent(uint8_t num, WStype_t type, uint8_t* payload, size_t length);
  static void wsEventCallback(uint8_t num, WStype_t type, uint8_t* payload, size_t length);
  void abortWsUpload(const char* tag);

  // File scanning
  void scanFiles(const char* path, const std::function<void(const FileInfo&)>& callback) const;
  bool isEpubFile(const String& filename) const;

  // Request handlers
  void handleRoot() const;
  void handleNotFound() const;
  void handleStatus() const;
  void handleFileList() const;
  void handleFileListData() const;
  void handleDownload() const;
  // Streams an already-open file to the client in 4KB chunks, feeding the
  // watchdog per write and aborting cleanly (rather than looping past a dead
  // connection) if a write stalls. Caller sets headers/content-length and
  // closes the file.
  void streamFileToClient(bobo::storage::File& file) const;
  void handleUpload(UploadState& state) const;
  void handleUploadPost(UploadState& state) const;
  void handleCreateFolder() const;
  void handleRename() const;
  void handleMove() const;
  void handleDelete() const;

  // Settings handlers
  void handleSettingsPage() const;
  void handleGetSettings() const;
  void handlePostSettings();

  // Font management handlers
  void handleFontsPage() const;
  void handleFontList() const;
  void handleFontUpload();
  void handleFontUploadData();
  void handleFontDelete();
  void handleFontRename();

  // Font upload state: one file at a time, staged in <root>/_up_<family>/ and
  // moved into the family only once it checked out (FontInstaller::commitUpload).
  struct FontUploadState {
    bobo::storage::File file;
    std::string familyName;   // folder on the card (ASCII, FontInstaller::safeName)
    std::string displayName;  // the user's name for it (name.txt), "" = keep
    std::string fileName;     // file in the folder
    std::string filePath;     // staged copy
    std::string error;        // machine code for the page: type, cff, ttc, format, space, sd, memory, name
    bool valid = false;
    bool committed = false;
    bool magicChecked = false;
    bool cpfont = false;
    size_t bytesWritten = 0;
    static constexpr size_t BUFFER_SIZE = 4096;
    std::unique_ptr<uint8_t[]> buffer;
    size_t bufferPos = 0;
    std::unique_ptr<crypto::Sha256> sha;
    uint32_t hanzi = 0;
    uint16_t gb2312 = 0;
    bool coverageRead = false;
  } fontUpload;
  void failFontUpload(const char* code);

  // Wi-Fi credential handlers
  void handleGetWifiNetworks() const;
  void handlePostWifiNetwork();
  void handleDeleteWifiNetwork();

  // App packages (CrossPointWebServerApps.cpp): GET /apps (upload page),
  // GET /api/apps/import (the import folder with each package's check),
  // POST /api/apps/import (multipart "package": a .zip of at most 2 MB, written
  // to the import folder; never installed from here), POST
  // /api/apps/import/delete?file=<name>. Installing takes a tap on the device.
  void registerAppImportRoutes();
  void handleAppsPage() const;
  void handleAppImportList() const;
  void handleAppImportUpload();
  void handleAppImportUploadData();
  void handleAppImportDelete();
  struct AppUploadState {
    bobo::storage::File file;
    std::string name;  // the package's file name in the import folder
    std::string part;  // where it is written until complete
    std::string error;  // name, size, sd, memory, aborted
    uint32_t bytes = 0;
    bool done = false;
    std::unique_ptr<uint8_t[]> buffer;
    size_t bufferPos = 0;
  } appUpload;
  uint32_t appImportChanges_ = 0;

  // Missing or malformed JSON sends a text/plain 400 response and returns false.
  bool readPlainJsonBody(JsonDocument& out) const;
  void sendJson(const JsonDocument& doc) const;
};
