// bobo-hal ESP32 backend for <bobo/net_https.h>: src/mcp/McpHttp (esp_http_client, the parked keep-alive
// connection), unchanged. Types are aliases and every function has the exact signature of the function it calls,
// always inlined. Included at the end of <bobo/net_https.h>; reaches a src/ header, so firmware sources only.
#pragma once

#include <mcp/McpHttp.h>

#include <cstddef>
#include <string>
#include <type_traits>
#include <vector>

namespace bobo::net::https {

using Header = ::mcp::HttpHeader;
using Response = ::mcp::HttpResponse;
using DataFn = ::mcp::DataFn;
using HeaderFn = ::mcp::HeaderFn;
using BodyFn = ::mcp::BodyFn;

BOBO_INLINE bool stream(const char* method, const std::string& url, const std::vector<Header>& headers,
                        const std::string& body, const int timeoutMs, const DataFn& onData, const HeaderFn& onHeader,
                        int& status) {
  return ::mcp::httpStream(method, url, headers, body, timeoutMs, onData, onHeader, status);
}
BOBO_INLINE bool streamBody(const char* method, const std::string& url, const std::vector<Header>& headers,
                            const size_t contentLength, const BodyFn& body, const int timeoutMs, const DataFn& onData,
                            const HeaderFn& onHeader, int& status) {
  return ::mcp::httpStreamBody(method, url, headers, contentLength, body, timeoutMs, onData, onHeader, status);
}
BOBO_INLINE bool request(const char* method, const std::string& url, const std::vector<Header>& headers,
                         const std::string& body, const size_t cap, const int timeoutMs, Response& out) {
  return ::mcp::httpRequest(method, url, headers, body, cap, timeoutMs, out);
}
BOBO_INLINE void closeIdle() { ::mcp::closeIdle(); }
BOBO_INLINE void trimIdle(const bool all = false) { ::mcp::trimIdle(all); }

}  // namespace bobo::net::https

static_assert(std::is_same_v<bobo::net::https::Header, mcp::HttpHeader>, "https::Header is mcp::HttpHeader");
