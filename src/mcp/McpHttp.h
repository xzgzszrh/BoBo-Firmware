#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// HTTPS for app tools, remote MCP servers, ELF apps, the app store and BoBo Cloud: any
// host, so it verifies against the IDF certificate bundle (mbedTLS) rather than the
// WeRead client's short list of pinned roots. A request brings the radio up when it is
// down (a WifiLease), and the connection it leaves open serves the next request to the
// same host a few seconds later (keep-alive within a burst).
namespace mcp {

struct HttpHeader {
  std::string name;
  std::string value;
};

struct HttpResponse {
  int status = 0;
  std::string body;  // first `cap` bytes
  std::string contentType;
  std::string sessionId;  // Mcp-Session-Id
  bool truncated = false;
};

using DataFn = std::function<bool(const uint8_t* data, size_t len)>;  // false aborts
using HeaderFn = std::function<void(const char* name, const char* value)>;
// Fills `buf` with the next body bytes (at most `cap`) and returns how many; 0 or less aborts.
using BodyFn = std::function<int(uint8_t* buf, size_t cap)>;

// method is "GET" or "POST"; url must be https://. `status` gets the HTTP
// status. False on transport errors or when onData aborts; any HTTP status,
// 4xx/5xx included, is a completed request.
bool httpStream(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                const std::string& body, int timeoutMs, const DataFn& onData, const HeaderFn& onHeader, int& status);

// The same with a streamed body of exactly `contentLength` bytes, pulled from
// `body` in chunks of at most 2 KB through the response buffer (no extra RAM):
// the whole body is sent before the response is read. A body that ends early
// or aborts fails the request (stage=body).
bool httpStreamBody(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                    size_t contentLength, const BodyFn& body, int timeoutMs, const DataFn& onData,
                    const HeaderFn& onHeader, int& status);

// The same, collecting up to `cap` body bytes.
bool httpRequest(const char* method, const std::string& url, const std::vector<HttpHeader>& headers,
                 const std::string& body, size_t cap, int timeoutMs, HttpResponse& out);

// Closes the kept-alive connection (NetworkStartup, before the radio goes down).
void closeIdle();
// Closes the kept-alive connection now (all: a pull or a voice session needs the RAM), else
// once it is too old to reuse or internal RAM runs short (main loop).
void trimIdle(bool all = false);

}  // namespace mcp
