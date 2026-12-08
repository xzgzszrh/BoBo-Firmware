#include "AuthCallbackParser.h"

namespace apps::authcallback {
namespace {
bool urlSafe(unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
         c == '.' || c == '~';
}

unsigned char lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

bool equalHeader(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (lower(a[i]) != lower(b[i])) return false;
  }
  return true;
}

bool token(unsigned char c) {
  if (urlSafe(c)) return true;
  constexpr std::string_view EXTRA = "!#$%&'*+^`|";
  return EXTRA.find(static_cast<char>(c)) != std::string_view::npos;
}

int hex(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  c = lower(c);
  return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

bool decode(char* data, size_t size, std::string_view& result) {
  size_t used = 0;
  for (size_t i = 0; i < size; ++i) {
    unsigned char c = data[i];
    if (c == '%') {
      if (size - i < 3) return false;
      const int hi = hex(data[i + 1]);
      const int lo = hex(data[i + 2]);
      if (hi < 0 || lo < 0) return false;
      c = static_cast<unsigned char>((hi << 4) | lo);
      i += 2;
    } else {
      if (c <= 0x20 || c >= 0x7f || c == '#') return false;
      if (c == '+') c = ' ';
    }
    if (c < 0x20 || c >= 0x7f) return false;
    data[used++] = static_cast<char>(c);
  }
  result = std::string_view(data, used);
  return true;
}

bool headersValid(std::string_view headers) {
  bool host = false;
  bool length = false;
  while (!headers.empty()) {
    const size_t end = headers.find("\r\n");
    if (end == std::string_view::npos) return false;
    const auto line = headers.substr(0, end);
    headers.remove_prefix(end + 2);
    if (line.empty()) return headers.empty() && host;
    const size_t colon = line.find(':');
    if (colon == 0 || colon == std::string_view::npos) return false;
    const auto name = line.substr(0, colon);
    for (const unsigned char c : name) {
      if (!token(c)) return false;
    }
    auto value = line.substr(colon + 1);
    for (const unsigned char c : value) {
      if ((c < 0x20 && c != '\t') || c >= 0x7f) return false;
    }
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
    if (equalHeader(name, "host")) {
      if (host || !equalHeader(value, "homeassistant.local:8123")) return false;
      host = true;
    } else if (equalHeader(name, "content-length")) {
      if (length || value != "0") return false;
      length = true;
    } else if (equalHeader(name, "transfer-encoding") || equalHeader(name, "expect") || equalHeader(name, "upgrade")) {
      return false;
    }
  }
  return false;
}
}  // namespace

void wipe(void* data, size_t size) {
  auto* p = static_cast<volatile unsigned char*>(data);
  while (size--) *p++ = 0;
}

bool validState(std::string_view state) {
  if (state.size() < STATE_MIN || state.size() > STATE_MAX) return false;
  for (const unsigned char c : state) {
    if (!urlSafe(c)) return false;
  }
  return true;
}

bool stateLength(const char* state, size_t& length) {
  length = 0;
  if (!state) return false;
  while (length <= STATE_MAX && state[length]) ++length;
  return length <= STATE_MAX && validState(std::string_view(state, length));
}

bool sameState(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  volatile unsigned char difference = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    difference = static_cast<unsigned char>(difference | (static_cast<unsigned char>(a[i]) ^ b[i]));
  }
  return difference == 0;
}

ParsedRequest parseRequest(char* data, size_t size, std::string_view expectedState) {
  if (!data || size > REQUEST_MAX || !validState(expectedState)) return {};
  const std::string_view request(data, size);
  const size_t firstLine = request.find("\r\n");
  if (firstLine == std::string_view::npos || firstLine > REQUEST_LINE_MAX || size - firstLine - 2 > HEADERS_MAX)
    return {};
  auto line = request.substr(0, firstLine);
  constexpr std::string_view PREFIX = "GET /?";
  constexpr std::string_view SUFFIX = " HTTP/1.1";
  if (line.size() <= PREFIX.size() + SUFFIX.size() || line.substr(0, PREFIX.size()) != PREFIX ||
      line.substr(line.size() - SUFFIX.size()) != SUFFIX || !headersValid(request.substr(firstLine + 2))) {
    return {};
  }
  size_t pos = PREFIX.size();
  const size_t end = firstLine - SUFFIX.size();
  unsigned seen = 0;
  std::string_view state;
  std::string_view code;
  while (pos < end) {
    size_t next = request.find('&', pos);
    if (next == std::string_view::npos || next > end) next = end;
    const size_t eq = request.find('=', pos);
    if (eq == std::string_view::npos || eq <= pos || eq >= next) return {};
    std::string_view key;
    std::string_view value;
    if (!decode(data + pos, eq - pos, key) || !decode(data + eq + 1, next - eq - 1, value) || value.empty()) return {};
    unsigned bit;
    if (key == "state") {
      bit = 1;
      if (!validState(value)) return {};
      state = value;
    } else if (key == "code") {
      bit = 2;
      if (value.size() > BOBO_AUTH_CODE_MAX) return {};
      code = value;
    } else if (key == "error") {
      bit = 4;
      if (value.size() > STATE_MAX) return {};
    } else {
      return {};
    }
    if (seen & bit) return {};
    seen |= bit;
    if (next == end) break;
    pos = next + 1;
    if (pos == end) return {};
  }
  if ((seen != 3 && seen != 5) || !sameState(state, expectedState)) return {};
  return {seen == 3 ? RequestKind::Code : RequestKind::Denied, code};
}

}  // namespace apps::authcallback
