#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "../../app-sdk/include/bobo_app.h"

namespace apps::authcallback {

inline constexpr char REDIRECT_URI[] = "http://homeassistant.local:8123";
inline constexpr size_t STATE_MIN = 16;
inline constexpr size_t STATE_MAX = 128;
inline constexpr size_t REQUEST_MAX = 6144;
inline constexpr size_t REQUEST_LINE_MAX = 3584;
inline constexpr size_t HEADERS_MAX = 2048;
inline constexpr uint32_t SESSION_MS = 600000;

void wipe(void* data, size_t size);
bool validState(std::string_view state);
// Inspects at most STATE_MAX + 1 bytes; no unbounded strlen on app input.
bool stateLength(const char* state, size_t& length);
bool sameState(std::string_view a, std::string_view b);

enum class RequestKind { Invalid, Code, Denied };
struct ParsedRequest {
  RequestKind kind = RequestKind::Invalid;
  std::string_view code;
};

// Complete CRLF-terminated HTTP/1.1 headers, with no following bytes. Decodes
// query fields in place, exactly once. Returned code borrows the input buffer.
ParsedRequest parseRequest(char* data, size_t size, std::string_view expectedState);

}  // namespace apps::authcallback
