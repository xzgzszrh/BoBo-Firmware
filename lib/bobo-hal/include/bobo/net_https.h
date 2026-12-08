// bobo-hal: the HTTPS request helper of the cloud, the apps and MCP.
// Any https:// host, verified against the certificate
// bundle with its host name (<bobo/net_http.h> security behaviour 1, 5, 6, 7, 8 apply).
//
// namespace bobo::net::https (from the backend, <bobo_backend/net_https.h>)
//   request(method, url, headers, body, cap, timeoutMs, Response& out)      first `cap` body bytes into out
//   stream(method, url, headers, body, timeoutMs, onData, onHeader, int& status)        body to a callback
//   streamBody(method, url, headers, contentLength, BodyFn, timeoutMs, onData, onHeader, status)  request body
//                  pulled in <= 2 KiB chunks through the response buffer (no extra RAM)
//   -> false on transport errors or when onData aborts; any HTTP status, 4xx/5xx included, is a completed request.
//   "GET" / "POST" only; https:// only; never follows a redirect; refuses below 12 KiB free / 4 KiB largest
//   internal block; logs no URL component, header or payload. One parked keep-alive connection is reused within
//   4 s for the same host and radio generation; closeIdle() closes it (the network service, before the link goes
//   down), trimIdle(all) when it is too old or RAM is short.
//   Header{name, value}, Response{status, body, contentType, sessionId, truncated}, DataFn, HeaderFn, BodyFn.
// Backends
//   ESP32: src/mcp/McpHttp (esp_http_client + esp_crt_bundle_attach), names mcp::http* / mcp::Http*.
//   SiFli: <bobo/net_http.h>'s HttpClient with setCABundle() and the same parking rule (4 s, same host, same
//          network_snapshot().generation).
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/net_https.h>
