// bobo-hal host backend for <bobo/net_https.h> (PC unit tests): declarations with the firmware's shapes; a test
// that calls them defines them (a scripted server), as test/planner_network's upload suite does for mcp::http*.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bobo::net::https {

struct Header {
  std::string name;
  std::string value;
};
struct Response {
  int status = 0;
  std::string body;
  std::string contentType;
  std::string sessionId;
  bool truncated = false;
};
using DataFn = std::function<bool(const uint8_t* data, size_t len)>;
using HeaderFn = std::function<void(const char* name, const char* value)>;
using BodyFn = std::function<int(uint8_t* buf, size_t cap)>;

bool stream(const char* method, const std::string& url, const std::vector<Header>& headers, const std::string& body,
            int timeoutMs, const DataFn& onData, const HeaderFn& onHeader, int& status);
bool streamBody(const char* method, const std::string& url, const std::vector<Header>& headers, size_t contentLength,
                const BodyFn& body, int timeoutMs, const DataFn& onData, const HeaderFn& onHeader, int& status);
bool request(const char* method, const std::string& url, const std::vector<Header>& headers, const std::string& body,
             size_t cap, int timeoutMs, Response& out);
void closeIdle();
void trimIdle(bool all = false);

}  // namespace bobo::net::https
