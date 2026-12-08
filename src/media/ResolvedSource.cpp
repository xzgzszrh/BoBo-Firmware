#include "ResolvedSource.h"

#include <algorithm>
#include <cstring>
#include <new>

#include "RadioProtocol.h"
#include "network/BoBoCloud.h"

namespace media::sources {
using bobo::svc::Result;
using View = std::string_view;
namespace {
bool digit(char c) { return c >= '0' && c <= '9'; }
bool lower(char c) { return c >= 'a' && c <= 'z'; }

// The endpoint emits three ASCII strings, none of which needs JSON escaping. Read only that
// subset. DOM lookup would silently collapse duplicate keys and may ignore trailing data.
struct ObjectReader {
  View rest;
  void space() { rest.remove_prefix(std::min(rest.find_first_not_of(" \r\t\n"), rest.size())); }
  bool take(char c) {
    space();
    if (rest.empty() || rest.front() != c) return false;
    rest.remove_prefix(1);
    return true;
  }
  bool string(View& value) {
    if (!take('"')) return false;
    const auto end = rest.find('"');
    if (end == View::npos) return false;
    value = rest.substr(0, end);
    for (unsigned char c : value)
      if (c < 32 || c >= 127 || c == '\\') return false;
    rest.remove_prefix(end + 1);
    return true;
  }
};
}  // namespace

bool detail::validId(View id) {
  if (id.substr(0, 8) == "episode.") {
    id.remove_prefix(8);
    return id.size() == 64 &&
           std::all_of(id.begin(), id.end(), [](char c) { return digit(c) || (c >= 'a' && c <= 'f'); });
  }
  if (id.substr(0, 6) != "radio.") return false;
  id.remove_prefix(6);
  return !id.empty() && id.size() <= 48 && (lower(id.front()) || digit(id.front())) &&
         std::all_of(id.begin(), id.end(), [](char c) { return lower(c) || digit(c) || c == '_' || c == '-'; });
}

Result detail::decode(View id, View reply, Destination to) {
  ObjectReader reader{reply};
  if (!reader.take('{')) return Result::Invalid;
  View found, codec, url;
  unsigned seen = 0;
  do {
    View key, value;
    if (!reader.string(key) || !reader.take(':') || !reader.string(value)) return Result::Invalid;
    const unsigned bit = key == "id" ? 1 : key == "codec" ? 2 : key == "url" ? 4 : 0;
    if (!bit || (seen & bit)) return Result::Invalid;
    seen |= bit;
    (bit == 1 ? found : bit == 2 ? codec : url) = value;
  } while (reader.take(','));
  if (!reader.take('}')) return Result::Invalid;
  reader.space();
  if (!reader.rest.empty() || seen != 7 || found != id) return Result::Invalid;
  if (codec != "mp3") return Result::Unsupported;

  // Only here, on a complete authenticated cloud response, derive the expected host. Use the
  // same canonical path, DNS-name and special-use suffix policy as the wire worker, not SD data.
  const auto slash = url.find('/', 8);
  if (url.substr(0, 8) != "https://" || slash == View::npos) return Result::Invalid;
  View host, path;
  const auto rc = radio::detail::endpoint({bobo::svc::MediaKind::Https, url, url.substr(8, slash - 8), 1}, host, path);
  if (rc != Result::Ok) return rc;
  // No IDNA implementation on this path. Do not accept malformed A-labels that a URL parser
  // would reject or normalize; the initial device subset uses straight ASCII DNS labels only.
  if (host.substr(0, 4) == "xn--" || host.find(".xn--") != View::npos) return Result::Unsupported;
  if (to.fixed) {
    auto& out = *to.fixed;
    if (url.size() >= sizeof(out.url) || host.size() >= sizeof(out.host)) return Result::Invalid;
    memcpy(out.url, url.data(), url.size());
    out.url[url.size()] = '\0';
    memcpy(out.host, host.data(), host.size());
    out.host[host.size()] = '\0';
    return Result::Ok;
  }
  if (!to.strings) return Result::Invalid;
  auto& out = *to.strings;
#if defined(__cpp_exceptions)
  try {
    out.url.reserve(url.size());
    out.host.reserve(host.size());
  } catch (const std::bad_alloc&) {
    return Result::NoSpace;
  }
#endif
  if (url.size() > out.url.capacity() || host.size() > out.host.capacity()) return Result::NoSpace;
  out.url.assign(url.data(), url.size());
  out.host.assign(host.data(), host.size());
  return Result::Ok;
}

Result resolve(const std::string& id, uint32_t generation, Resolved& out) {
  out.url.clear();
  out.host.clear();
  return bobocloud::requestMediaSource(id, generation, {nullptr, &out});
}

Result resolve(const std::string& id, uint32_t generation, FixedResolved& out) {
  out.url[0] = out.host[0] = '\0';
  return bobocloud::requestMediaSource(id, generation, {&out, nullptr});
}
}  // namespace media::sources
