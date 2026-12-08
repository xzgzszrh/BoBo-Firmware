#include "WebDAVHandler.h"

#include <FsHelpers.h>
#include <bobo/storage.h>
#include <Logging.h>

#include "CrossPointWebServerInternal.h"
#include "ProtectedPaths.h"
#include "reading/LibraryEvents.h"
#include "util/TaskWatchdog.h"

namespace {
// RFC 1123 date format helper: "Sun, 06 Nov 1994 08:49:37 GMT"
// ESP32 doesn't have real-time clock set by default, so we use a fixed epoch date
// as a fallback. The date is not critical for WebDAV Class 1 operations.
const char* FIXED_DATE = "Thu, 01 Jan 2024 00:00:00 GMT";
}  // namespace

// ── RequestHandler interface ─────────────────────────────────────────────────

bool WebDAVHandler::canHandle(WebServer& server, HTTPMethod method, const String& uri) {
  (void)server;
  (void)uri;
  switch (method) {
    case HTTP_OPTIONS:
    case HTTP_PROPFIND:
    case HTTP_GET:
    case HTTP_HEAD:
    case HTTP_PUT:
    case HTTP_DELETE:
    case HTTP_MKCOL:
    case HTTP_MOVE:
    case HTTP_COPY:
    case HTTP_LOCK:
    case HTTP_UNLOCK:
      return true;
    default:
      return false;
  }
}

bool WebDAVHandler::canRaw(WebServer& server, const String& uri) {
  (void)uri;
  return server.method() == HTTP_PUT;
}

void WebDAVHandler::raw(WebServer& server, const String& uri, HTTPRaw& raw) {
  (void)uri;
  if (raw.status == RAW_START) {
    _putPath = getRequestPath(server);
    if (isProtectedPath(_putPath)) {
      _putOk = false;
      return;
    }

    // Ensure parent directory exists
    if (!parentExists(_putPath)) {
      _putOk = false;
      return;
    }

    if (_putFile) _putFile.close();
    _putExisted = bobo::storage::exists(_putPath.c_str());

    if (_putExisted) {
      bobo::storage::File existing = bobo::storage::open(_putPath.c_str());
      if (existing && existing.isDirectory()) {
        existing.close();
        _putOk = false;
        return;
      }
      if (existing) existing.close();
    }

    // Write to a temp file to avoid destroying the original on failed upload
    String tempPath = _putPath + ".davtmp";
    bobo::storage::remove(tempPath.c_str());
    _putOk = bobo::storage::openFileForWrite("DAV", tempPath, _putFile);
    LOG_DBG("DAV", "PUT START: %s", _putPath.c_str());

  } else if (raw.status == RAW_WRITE) {
    if (_putFile && _putOk) {
      resetTaskWatchdogIfSubscribed();
      size_t written = _putFile.write(raw.buf, raw.currentSize);
      if (written != raw.currentSize) {
        _putOk = false;
      }
    }

  } else if (raw.status == RAW_END) {
    // upstream 3c42dfde (#4472): close() writes the final size, so a failed close must not replace the
    // original; and the swap must not delete the original and then the only new copy when the rename
    // fails (handlePut keeps the temp in that case).
    if (_putFile && !_putFile.close()) _putOk = false;
    if (_putOk) {
      String tempPath = _putPath + ".davtmp";
      _putOk = bobo::storage::replaceFile(tempPath.c_str(), _putPath.c_str());
    }
    LOG_DBG("DAV", "PUT END: %u bytes, ok=%d", raw.totalSize, _putOk);

  } else if (raw.status == RAW_ABORTED) {
    if (_putFile) _putFile.close();
    String tempPath = _putPath + ".davtmp";
    bobo::storage::remove(tempPath.c_str());
    _putOk = false;
  }
}

bool WebDAVHandler::handle(WebServer& server, HTTPMethod method, const String& uri) {
  (void)uri;
  switch (method) {
    case HTTP_OPTIONS:
      handleOptions(server);
      return true;
    case HTTP_PROPFIND:
      handlePropfind(server);
      return true;
    case HTTP_GET:
      handleGet(server);
      return true;
    case HTTP_HEAD:
      handleHead(server);
      return true;
    case HTTP_PUT:
      handlePut(server);
      return true;
    case HTTP_DELETE:
      handleDelete(server);
      return true;
    case HTTP_MKCOL:
      handleMkcol(server);
      return true;
    case HTTP_MOVE:
      handleMove(server);
      return true;
    case HTTP_COPY:
      handleCopy(server);
      return true;
    case HTTP_LOCK:
      handleLock(server);
      return true;
    case HTTP_UNLOCK:
      handleUnlock(server);
      return true;
    default:
      return false;
  }
}

// ── OPTIONS ──────────────────────────────────────────────────────────────────

void WebDAVHandler::handleOptions(WebServer& s) {
  s.sendHeader("DAV", "1");
  s.sendHeader("Allow",
               "OPTIONS, GET, HEAD, PUT, DELETE, "
               "PROPFIND, MKCOL, MOVE, COPY, LOCK, UNLOCK");
  s.sendHeader("MS-Author-Via", "DAV");
  s.send(200);
  LOG_DBG("DAV", "OPTIONS %s", s.uri().c_str());
}

// ── PROPFIND ─────────────────────────────────────────────────────────────────

void WebDAVHandler::handlePropfind(WebServer& s) {
  String path = getRequestPath(s);
  int depth = getDepth(s);

  LOG_DBG("DAV", "PROPFIND %s depth=%d", path.c_str(), depth);

  // upstream 9d76fc7b (#4263): PROPFIND checked no protected path at all.
  if (isProtectedPath(path)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  // Check if path exists
  if (!bobo::storage::exists(path.c_str()) && path != "/") {
    s.send(404, "text/plain", "Not Found");
    return;
  }

  bobo::storage::File root = bobo::storage::open(path.c_str());
  if (!root) {
    if (path == "/") {
      // Root should always work — send minimal response
      s.setContentLength(CONTENT_LENGTH_UNKNOWN);
      s.send(207, "application/xml; charset=\"utf-8\"", "");
      s.sendContent(
          "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
          "<D:multistatus xmlns:D=\"DAV:\">\n");
      sendPropEntry(s, "/", true, 0);
      s.sendContent("</D:multistatus>\n");
      s.sendContent("");
      return;
    }
    s.send(500, "text/plain", "Failed to open");
    return;
  }

  bool isDir = root.isDirectory();

  s.setContentLength(CONTENT_LENGTH_UNKNOWN);
  s.send(207, "application/xml; charset=\"utf-8\"", "");
  s.sendContent(
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<D:multistatus xmlns:D=\"DAV:\">\n");

  // Entry for the resource itself
  if (isDir) {
    sendPropEntry(s, path, true, 0);
  } else {
    sendPropEntry(s, path, false, root.size());
    root.close();
    s.sendContent("</D:multistatus>\n");
    s.sendContent("");
    return;
  }

  // If depth > 0 and it's a directory, list children
  if (depth > 0) {
    bobo::storage::File file = root.openNextFile();
    char name[500];
    String fileName;
    while (file) {
      file.getName(name, sizeof(name));
      fileName = name;

      // Skip hidden/protected items
      if (!webserver::isProtectedItemName(fileName)) {
        const bool childIsDir = file.isDirectory();
        sendPropEntry(s, webserver::joinPath(path, fileName), childIsDir, childIsDir ? 0 : file.size());
      }

      file.close();
      yield();
      resetTaskWatchdogIfSubscribed();
      file = root.openNextFile();
    }
  }

  root.close();
  s.sendContent("</D:multistatus>\n");
  s.sendContent("");
}

void WebDAVHandler::sendPropEntry(WebServer& s, const String& path, bool isDir, size_t size) const {
  String href;
  urlEncodePath(path, href);
  // Ensure directory hrefs end with /
  if (isDir && !href.endsWith("/")) href += "/";

  String xml;
  xml.reserve(href.length() + 320);  // one allocation for the whole entry
  xml += "<D:response><D:href>";
  xml += href;
  xml += "</D:href><D:propstat><D:prop>";

  if (isDir) {
    xml += "<D:resourcetype><D:collection/></D:resourcetype>";
  } else {
    xml += "<D:resourcetype/>";
    xml += "<D:getcontentlength>";
    xml += String(size);
    xml += "</D:getcontentlength>";
    xml += "<D:getcontenttype>";
    xml += getMimeType(path);
    xml += "</D:getcontenttype>";
  }

  xml += "<D:getlastmodified>";
  xml += FIXED_DATE;
  xml += "</D:getlastmodified>";

  xml += "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>\n";

  s.sendContent(xml);
}

// ── GET ──────────────────────────────────────────────────────────────────────

void WebDAVHandler::handleGet(WebServer& s) {
  String path = getRequestPath(s);
  LOG_DBG("DAV", "GET %s", path.c_str());

  if (isProtectedPath(path)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  if (!bobo::storage::exists(path.c_str())) {
    s.send(404, "text/plain", "Not Found");
    return;
  }

  bobo::storage::File file = bobo::storage::open(path.c_str());
  if (!file) {
    s.send(500, "text/plain", "Failed to open file");
    return;
  }
  if (file.isDirectory()) {
    file.close();
    // For directories, return a PROPFIND-like response or redirect
    s.send(405, "text/plain", "Method Not Allowed");
    return;
  }

  const size_t fileSize = file.size();
  file.close();

  s.setContentLength(fileSize);
  s.send(200, getMimeType(path), "");

  // **This used to be `client.write(file)`, and it sent exactly one byte.**
  //
  // It worked while `Storage.open()` returned an SdFat `FsFile`, which derives
  // from `Stream`: the call matched `NetworkClient::write(Stream&)` and streamed
  // the file. `HalFile` derives from `Print`, not `Stream` (lib/hal/HalStorage.h),
  // so that overload stopped matching, the compiler took `HalFile::operator bool()`
  // instead, promoted the `true` to `uint8_t`, and wrote a single `0x01`. **The
  // call site never changed; its meaning did**, and nothing warned because every
  // step is a legal conversion.
  //
  // The reply still carried the real Content-Length, so a client waited for a
  // body that never arrived and reported a truncated transfer rather than an
  // error, which is why this reads as a flaky network rather than a server bug.
  NetworkClient client = s.client();
  if (!bobo::storage::readFileToStream(path.c_str(), client)) {
    LOG_ERR("DAV", "GET %s: failed to stream file", path.c_str());
  }
}

// ── HEAD ─────────────────────────────────────────────────────────────────────

void WebDAVHandler::handleHead(WebServer& s) {
  String path = getRequestPath(s);
  LOG_DBG("DAV", "HEAD %s", path.c_str());

  if (isProtectedPath(path)) {
    s.send(403, "text/plain", "");
    return;
  }

  if (!bobo::storage::exists(path.c_str())) {
    s.send(404, "text/plain", "");
    return;
  }

  bobo::storage::File file = bobo::storage::open(path.c_str());
  if (!file) {
    s.send(500, "text/plain", "");
    return;
  }

  if (file.isDirectory()) {
    file.close();
    s.send(200, "text/html", "");
    return;
  }

  s.setContentLength(file.size());
  s.send(200, getMimeType(path), "");
  file.close();
}

// ── PUT ──────────────────────────────────────────────────────────────────────

void WebDAVHandler::handlePut(WebServer& s) {
  // Body was already received via canRaw/raw callbacks
  String path = getRequestPath(s);
  LOG_DBG("DAV", "PUT %s", path.c_str());

  if (isProtectedPath(path)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  if (!_putOk) {
    String tempPath = path + ".davtmp";
    // upstream 3c42dfde: a failed replace may already have removed the original; the temp is then the only copy.
    if (!_putExisted || bobo::storage::exists(path.c_str())) bobo::storage::remove(tempPath.c_str());
    s.send(500, "text/plain", "Write failed - incomplete upload or disk full");
    return;
  }

  s.send(_putExisted ? 204 : 201);
  reading::noteBookAdded(path.c_str());
  LOG_DBG("DAV", "PUT complete: %s", path.c_str());
}

// ── DELETE ───────────────────────────────────────────────────────────────────

void WebDAVHandler::handleDelete(WebServer& s) {
  String path = getRequestPath(s);
  LOG_DBG("DAV", "DELETE %s", path.c_str());

  if (path == "/") {
    s.send(403, "text/plain", "Cannot delete root");
    return;
  }

  if (isProtectedPath(path)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  if (!bobo::storage::exists(path.c_str())) {
    s.send(404, "text/plain", "Not Found");
    return;
  }

  bobo::storage::File file = bobo::storage::open(path.c_str());
  if (!file) {
    s.send(500, "text/plain", "Failed to open");
    return;
  }

  if (file.isDirectory()) {
    // Check if directory is empty
    bobo::storage::File entry = file.openNextFile();
    if (entry) {
      entry.close();
      file.close();
      s.send(409, "text/plain", "Directory not empty");
      return;
    }
    file.close();
    if (bobo::storage::rmdir(path.c_str())) {
      s.send(204);
    } else {
      s.send(500, "text/plain", "Failed to remove directory");
    }
  } else {
    file.close();
    if (bobo::storage::remove(path.c_str())) {
      reading::noteBookRemoved(path.c_str());
      s.send(204);
    } else {
      s.send(500, "text/plain", "Failed to delete file");
    }
  }
}

// ── MKCOL ────────────────────────────────────────────────────────────────────

void WebDAVHandler::handleMkcol(WebServer& s) {
  String path = getRequestPath(s);
  LOG_DBG("DAV", "MKCOL %s", path.c_str());

  if (isProtectedPath(path)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  // MKCOL must not have a body (RFC 4918)
  if (s.clientContentLength() > 0) {
    s.send(415, "text/plain", "Unsupported Media Type");
    return;
  }

  if (bobo::storage::exists(path.c_str())) {
    s.send(405, "text/plain", "Already exists");
    return;
  }

  // Check parent exists
  if (!parentExists(path)) {
    s.send(409, "text/plain", "Parent directory does not exist");
    return;
  }

  if (bobo::storage::mkdir(path.c_str())) {
    s.send(201);
    LOG_DBG("DAV", "Created directory: %s", path.c_str());
  } else {
    s.send(500, "text/plain", "Failed to create directory");
  }
}

// ── MOVE ─────────────────────────────────────────────────────────────────────

void WebDAVHandler::handleMove(WebServer& s) {
  String srcPath = getRequestPath(s);
  String dstPath = getDestinationPath(s);
  bool overwrite = getOverwrite(s);

  LOG_DBG("DAV", "MOVE %s -> %s (overwrite=%d)", srcPath.c_str(), dstPath.c_str(), overwrite);

  if (srcPath == "/") {
    s.send(403, "text/plain", "Cannot move root");
    return;
  }

  if (isProtectedPath(srcPath) || isProtectedPath(dstPath)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  if (dstPath.isEmpty()) {
    s.send(400, "text/plain", "Missing Destination header");
    return;
  }

  if (srcPath == dstPath) {
    s.send(204);
    return;
  }

  if (!bobo::storage::exists(srcPath.c_str())) {
    s.send(404, "text/plain", "Source not found");
    return;
  }

  // Check destination parent exists
  if (!parentExists(dstPath)) {
    s.send(409, "text/plain", "Destination parent does not exist");
    return;
  }

  bool dstExists = bobo::storage::exists(dstPath.c_str());
  if (dstExists && !overwrite) {
    s.send(412, "text/plain", "Destination exists and Overwrite is F");
    return;
  }

  if (dstExists) {
    bobo::storage::remove(dstPath.c_str());
  }

  bobo::storage::File file = bobo::storage::open(srcPath.c_str());
  if (!file) {
    s.send(500, "text/plain", "Failed to open source");
    return;
  }

  bool success = file.rename(dstPath.c_str());
  file.close();
  if (success) reading::noteBookMoved(srcPath.c_str(), dstPath.c_str());

  if (success) {
    s.send(dstExists ? 204 : 201);
  } else {
    s.send(500, "text/plain", "Move failed");
  }
}

// ── COPY ─────────────────────────────────────────────────────────────────────

void WebDAVHandler::handleCopy(WebServer& s) {
  String srcPath = getRequestPath(s);
  String dstPath = getDestinationPath(s);
  bool overwrite = getOverwrite(s);

  LOG_DBG("DAV", "COPY %s -> %s (overwrite=%d)", srcPath.c_str(), dstPath.c_str(), overwrite);

  if (isProtectedPath(srcPath) || isProtectedPath(dstPath)) {
    s.send(403, "text/plain", "Forbidden");
    return;
  }

  if (dstPath.isEmpty()) {
    s.send(400, "text/plain", "Missing Destination header");
    return;
  }

  if (srcPath == dstPath) {
    s.send(204);
    return;
  }

  if (!bobo::storage::exists(srcPath.c_str())) {
    s.send(404, "text/plain", "Source not found");
    return;
  }

  bobo::storage::File srcFile = bobo::storage::open(srcPath.c_str());
  if (!srcFile) {
    s.send(500, "text/plain", "Failed to open source");
    return;
  }

  if (srcFile.isDirectory()) {
    srcFile.close();
    s.send(403, "text/plain", "Cannot copy directories");
    return;
  }

  // Check destination parent exists
  if (!parentExists(dstPath)) {
    srcFile.close();
    s.send(409, "text/plain", "Destination parent does not exist");
    return;
  }

  bool dstExists = bobo::storage::exists(dstPath.c_str());
  if (dstExists && !overwrite) {
    srcFile.close();
    s.send(412, "text/plain", "Destination exists and Overwrite is F");
    return;
  }

  if (dstExists) {
    bobo::storage::remove(dstPath.c_str());
  }

  bobo::storage::File dstFile;
  if (!bobo::storage::openFileForWrite("DAV", dstPath, dstFile)) {
    srcFile.close();
    s.send(500, "text/plain", "Failed to create destination");
    return;
  }

  // Streaming copy with 4KB buffer on stack
  uint8_t buf[4096];
  bool copyOk = true;
  while (srcFile.available()) {
    resetTaskWatchdogIfSubscribed();
    int bytesRead = srcFile.read(buf, sizeof(buf));
    if (bytesRead <= 0) {
      copyOk = bytesRead == 0;  // upstream 3c42dfde: an SD read error is a failed copy, not a short one
      break;
    }
    size_t written = dstFile.write(buf, bytesRead);
    if (written != (size_t)bytesRead) {
      copyOk = false;
      break;
    }
  }

  srcFile.close();
  dstFile.close();

  if (copyOk) {
    reading::noteBookAdded(dstPath.c_str());
    s.send(dstExists ? 204 : 201);
  } else {
    bobo::storage::remove(dstPath.c_str());
    s.send(500, "text/plain", "Copy failed - disk full?");
  }
}

// ── LOCK / UNLOCK (dummy for client compatibility) ───────────────────────────

void WebDAVHandler::handleLock(WebServer& s) {
  String path = getRequestPath(s);
  LOG_DBG("DAV", "LOCK %s (dummy)", path.c_str());

  // Return a dummy lock token for client compatibility
  String xml =
      "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
      "<D:prop xmlns:D=\"DAV:\">\n"
      "<D:lockdiscovery><D:activelock>\n"
      "<D:locktype><D:write/></D:locktype>\n"
      "<D:lockscope><D:exclusive/></D:lockscope>\n"
      "<D:depth>infinity</D:depth>\n"
      "<D:owner><D:href>bobo</D:href></D:owner>\n"
      "<D:timeout>Second-3600</D:timeout>\n"
      "<D:locktoken><D:href>urn:uuid:dummy-lock-token</D:href></D:locktoken>\n"
      "<D:lockroot><D:href>/</D:href></D:lockroot>\n"
      "</D:activelock></D:lockdiscovery>\n"
      "</D:prop>\n";

  s.sendHeader("Lock-Token", "<urn:uuid:dummy-lock-token>");
  s.send(200, "application/xml; charset=\"utf-8\"", xml);
}

void WebDAVHandler::handleUnlock(WebServer& s) {
  LOG_DBG("DAV", "UNLOCK %s (dummy)", s.uri().c_str());
  s.send(204);
}

// ── Utility functions ────────────────────────────────────────────────────────

String WebDAVHandler::getRequestPath(WebServer& s) const {
  return webserver::normalizeWebPath(WebServer::urlDecode(s.uri()));
}

String WebDAVHandler::getDestinationPath(WebServer& s) const {
  String dest = s.header("Destination");
  if (dest.isEmpty()) return "";

  // Extract path from full URL: http://host/path -> /path
  // Find the third slash (after http://)
  int schemeEnd = dest.indexOf("://");
  if (schemeEnd >= 0) {
    int pathStart = dest.indexOf('/', schemeEnd + 3);
    if (pathStart >= 0) {
      dest = dest.substring(pathStart);
    } else {
      dest = "/";
    }
  }

  return webserver::normalizeWebPath(WebServer::urlDecode(dest));
}

bool WebDAVHandler::parentExists(const String& path) {
  const int lastSlash = path.lastIndexOf('/');
  return lastSlash <= 0 || bobo::storage::exists(path.substring(0, lastSlash).c_str());
}

void WebDAVHandler::urlEncodePath(const String& path, String& out) const {
  out = "";
  for (unsigned int i = 0; i < path.length(); i++) {
    char c = path.charAt(i);
    if (c == '/') {
      out += '/';
    } else if (c == ' ') {
      out += "%20";
    } else if (c == '%') {
      out += "%25";
    } else if (c == '#') {
      out += "%23";
    } else if (c == '?') {
      out += "%3F";
    } else if (c == '&') {
      out += "%26";
    } else if ((uint8_t)c > 127) {
      // Encode non-ASCII bytes
      char hex[4];
      snprintf(hex, sizeof(hex), "%%%02X", (uint8_t)c);
      out += hex;
    } else {
      out += c;
    }
  }
}

bool WebDAVHandler::isProtectedPath(const String& path) const {
  // upstream 9d76fc7b (#4263): the file manager's check, which also covers the credential stores' 8.3
  // aliases (/BOBO~1/wifi.json), which no segment check can map back to the long name.
  if (protectedpaths::isSensitivePath(path.c_str())) return true;

  // Check every segment of the path, not just the last one.
  // This prevents access to e.g. /.hidden/somefile or /System Volume Information/foo
  int start = 0;
  while (start < (int)path.length()) {
    if (path.charAt(start) == '/') {
      start++;
      continue;
    }
    int end = path.indexOf('/', start);
    if (end == -1) end = path.length();

    // upstream 9d76fc7b: SdFat skips leading spaces and drops trailing dots and spaces when it opens a
    // name, so check the name it would actually open (/%20.bobo is .bobo).
    int first = start;
    int last = end;
    while (first < last && path.charAt(first) == ' ') first++;
    if (first < last && path.charAt(first) == '.') return true;
    while (last > first && (path.charAt(last - 1) == '.' || path.charAt(last - 1) == ' ')) last--;
    if (webserver::isProtectedItemName(path.substring(first, last))) return true;

    start = end + 1;
  }

  return false;
}

int WebDAVHandler::getDepth(WebServer& s) const {
  // "1", "infinity" or missing → treat as 1 (Class 1 servers don't need to support infinity)
  return s.header("Depth") == "0" ? 0 : 1;
}

bool WebDAVHandler::getOverwrite(WebServer& s) const {
  String ow = s.header("Overwrite");
  if (ow == "F" || ow == "f") return false;
  return true;  // Default is T
}

const char* WebDAVHandler::getMimeType(const String& path) {
  if (FsHelpers::hasEpubExtension(path)) return "application/epub+zip";
  if (FsHelpers::checkFileExtension(path, ".pdf")) return "application/pdf";
  if (FsHelpers::hasTxtExtension(path)) return "text/plain";
  if (FsHelpers::checkFileExtension(path, ".html") || FsHelpers::checkFileExtension(path, ".htm")) return "text/html";
  if (FsHelpers::checkFileExtension(path, ".css")) return "text/css";
  if (FsHelpers::checkFileExtension(path, ".js")) return "application/javascript";
  if (FsHelpers::checkFileExtension(path, ".json")) return "application/json";
  if (FsHelpers::checkFileExtension(path, ".xml")) return "application/xml";
  if (FsHelpers::hasJpgExtension(path)) return "image/jpeg";
  if (FsHelpers::hasPngExtension(path)) return "image/png";
  if (FsHelpers::hasGifExtension(path)) return "image/gif";
  if (FsHelpers::checkFileExtension(path, ".svg")) return "image/svg+xml";
  if (FsHelpers::checkFileExtension(path, ".zip")) return "application/zip";
  if (FsHelpers::checkFileExtension(path, ".gz")) return "application/gzip";
  return "application/octet-stream";
}
