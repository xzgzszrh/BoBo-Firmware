// bobo-hal: the HTTP and WebSocket servers of the LAN file transfer.
// One user today: src/network/CrossPointWebServer (+ its Files/Settings/Apps parts
// and WebDAVHandler) - the 文件传输 page and the app import page, on the joined network or on the device's own
// open access point "BoBo-Reader" (with a captive-portal DNS answering every name with the device).
//
// Types (from the backend, <bobo_backend/net_server.h>)
//   HttpServer  route table on port 80: on(path, method, handler[, uploadHandler]), onNotFound, collectHeaders,
//               enableCORS(true), begin/stop/handleClient (polled from the page's loop), arg/hasArg/header/
//               method/uri, upload() (multipart uploads streamed to the card), send/sendHeader/sendContent for
//               streamed listings, client() for raw writes. (ESP32: Arduino-ESP32 WebServer)
//   WsServer    WebSocket server on port 81 for the fast upload: a text frame "START:<name>:<size>:<path>",
//               answered READY or ERROR:<why>, then binary chunks, DONE at the end; begin/loop/close,
//               onEvent(num, type, payload, len), sendTXT. (ESP32: links2004/WebSockets 2.7.3 WebSocketsServer)
//   DnsServer   the captive portal of the access point: start(port 53, "*", apIP), processNextRequest() from the
//               page's loop, stop(); every name answers with the device. (ESP32: Arduino-ESP32 DNSServer)
// The request/upload vocabulary (HTTPUpload, HTTPMethod / HTTP_GET ..., WStype_t, DNSReplyCode) stays the ESP32
// library's at the call sites for now; a SiFli server provides the same names (the subset CrossPointWebServer uses).
//
// ESP32: the three names only (forward declarations, see the backend). The LAN-transfer sources keep including
// <WebServer.h> / <WebSocketsServer.h> / <DNSServer.h> and keep the ESP32 class names in this step: PlatformIO's
// library finder links a library where the first header that includes it is found, so moving those includes
// behind bobo-hal would move WebServer and DNSServer in the 4.7" link. They switch
// to these names together with the SiFli server.
//
// Behaviour every backend keeps (src/network/CrossPointWebServer*.cpp, ProtectedPaths.h, WebDAVHandler.cpp):
//   - Protected items: dot-files and hidden items are never listed or written; the credential stores (Wi-Fi,
//     settings, WeRead sessions), app state with tokens, voice capsules and sync logs are never read or written by
//     any web request, HTTP or WebDAV. Paths are canonicalised first ("//", "/./", "..") and compared the way the
//     card opens them (leading spaces, trailing dots/spaces dropped, case-insensitive, 8.3 aliases such as
//     BOBO~1 recognised) - a SiFli FAT layer must open names the same way or ProtectedPaths.h must learn its rules.
//   - Uploads stream to the card through bobo::storage (no whole-file RAM buffer); the START size token is
//     validated (digits, optional leading '+'), an existing file is not overwritten.
//   - While the server runs: no modem sleep, the station's auto-reconnect on (WiFi.setSleep(false),
//     setAutoReconnect(true) in CrossPointWebServer::begin); NetworkStartup restores its own rules afterwards.
//
// SiFli mapping: no ready RT-Thread component for either. HttpServer = the platform's portal HTTP server
// (src/services/portal/portal_http.h) or a port of the WebServer subset above onto lwIP sockets; WsServer = the
// links2004 framing on the same sockets. The access point is wlan1 at 192.168.169.1 (<bobo/net_wifi.h>), the
// captive DNS a small UDP responder on port 53.
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/net_server.h>
