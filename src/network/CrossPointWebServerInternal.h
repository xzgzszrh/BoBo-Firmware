#pragma once

// Helpers shared by the CrossPointWebServer translation units
// (CrossPointWebServer*.cpp). Not part of the server's public API.

#include <Arduino.h>
#include <ArduinoJson.h>

#include <cstddef>

class WebServer;

namespace webserver {

// Arduino's WebServer retains the parsed request arguments (including a JSON
// "plain" body) until the next request; this frees them immediately.
void releaseRequestArguments(WebServer* server);

// Items listed in HIDDEN_ITEMS ("System Volume Information", ...).
bool isHiddenItemName(const String& name);
// "."-prefixed or hidden item names, which the web UI may not create or touch.
bool isProtectedItemName(const String& name);
// "/"-rooted path without a trailing slash; never empty ("/" for the root).
String normalizeWebPath(const String& inputPath);
// `dir` + "/" + `name`, without doubling the separator after the root.
String joinPath(const String& dir, const String& name);

// Serves a gzip'd asset baked into flash, answering If-None-Match with 304.
void sendStaticContent(WebServer* server, const char* data, size_t len, const char* etag, const char* contentType);

// Streams a JSON array response one element at a time, so the whole body is
// never resident. Elements that overflow the element buffer are skipped.
class JsonArrayStream {
 public:
  explicit JsonArrayStream(WebServer& server);
  // Returns false (element skipped) when `doc` does not fit the buffer.
  bool add(const JsonDocument& doc);
  // Closes the array and ends the chunked response.
  void finish();

 private:
  WebServer& server_;
  bool seenFirst_ = false;
  char output_[512];
};

}  // namespace webserver
