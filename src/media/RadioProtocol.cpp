#include "RadioProtocol.h"

#include <algorithm>

namespace media::radio::detail {
namespace {
bool lower(char c) { return c >= 'a' && c <= 'z'; }
bool ieq(View a, View b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const char c = a[i];
    if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != b[i]) return false;
  }
  return true;
}
View trim(View v) {
  while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.remove_prefix(1);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.remove_suffix(1);
  return v;
}
}  // namespace

Result endpoint(const PlaybackMedia& grant, View& host, View& path) {
  using namespace bobo::svc;
  if (!grant.ref || grant.kind != MediaKind::Https) return Result::Denied;
  const auto rc = validatePlaybackMedia(grant);  // exact host from separate grant, canonical HTTPS path only
  if (rc != Result::Ok) return rc;
  host = grant.allowedHttpsHost;
  const auto tld = host.substr(host.rfind('.') + 1);
  if (tld.size() < 2 || !std::all_of(tld.begin(), tld.end(), lower) || tld == "local" || tld == "internal" ||
      tld == "localhost" || tld == "arpa" || tld == "onion" || tld == "test" || tld == "example" || tld == "invalid" ||
      tld == "lan" || tld == "home" || tld == "localdomain")
    return Result::Denied;
  path = grant.locator.substr(8 + host.size());
  return Result::Ok;
}

bool publicV4(uint32_t ip) {
  const auto a = ip >> 24, b = (ip >> 16) & 255, c = (ip >> 8) & 255;
  // Conservative IPv4-only policy, including shared, documentation, protocol assignment,
  // anycast, benchmarking, loopback, link-local, multicast and future/reserved blocks.
  return a != 0 && a != 10 && a != 127 && a < 224 && !(a == 100 && b >= 64 && b < 128) && !(a == 169 && b == 254) &&
         !(a == 172 && b >= 16 && b < 32) &&
         !(a == 192 && (b == 168 || (b == 0 && (c == 0 || c == 2)) || (b == 88 && c == 99) || (b == 31 && c == 196) ||
                        (b == 52 && c == 193) || (b == 175 && c == 48))) &&
         !(a == 198 && (b == 18 || b == 19 || (b == 51 && c == 100))) && !(a == 203 && b == 0 && c == 113);
}

Result response(View headers, Codec expected, uint64_t& remaining) {
  remaining = UINT64_MAX;
  const auto eol = headers.find("\r\n");
  if (eol == View::npos) return Result::Invalid;
  const auto status = headers.substr(0, eol);
  for (unsigned char c : status)
    if (c < 32 || c == 127) return Result::Invalid;
  // No redirect facility, even for same-origin 30x. No playlists, auth challenges or partial responses.
  if ((status.substr(0, 12) != "HTTP/1.0 200" && status.substr(0, 12) != "HTTP/1.1 200") ||
      (status.size() != 12 && status[12] != ' '))
    return Result::Denied;
  headers.remove_prefix(eol + 2);
  bool type = false;
  while (headers != "\r\n") {
    const auto end = headers.find("\r\n");
    if (end == View::npos) return Result::Invalid;
    const auto line = headers.substr(0, end);
    headers.remove_prefix(end + 2);
    const auto colon = line.find(':');
    if (colon == 0 || colon == View::npos) return Result::Invalid;
    const auto name = line.substr(0, colon), value = trim(line.substr(colon + 1));
    for (const auto c : name)
      if (!lower(c) && !(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9') && c != '-') return Result::Invalid;
    for (unsigned char c : value)
      if ((c < 32 && c != '\t') || c == 127) return Result::Invalid;
    if (ieq(name, "transfer-encoding") || ieq(name, "location") || ieq(name, "content-range") ||
        (ieq(name, "content-encoding") && !ieq(value, "identity")) || (ieq(name, "icy-metaint") && value != "0"))
      return Result::Unsupported;
    if (ieq(name, "content-type")) {
      const auto mime = trim(value.substr(0, value.find(';')));
      if (type || !(expected == Codec::Mp3
                        ? ieq(mime, "audio/mpeg")
                        : ieq(mime, "audio/aac") || ieq(mime, "audio/aacp") || ieq(mime, "audio/vnd.dlna.adts")))
        return Result::Unsupported;
      type = true;
    } else if (ieq(name, "content-length")) {
      if (remaining != UINT64_MAX || value.empty() || value.size() > 18) return Result::Invalid;
      remaining = 0;
      for (char c : value) {
        if (c < '0' || c > '9') return Result::Invalid;
        remaining = remaining * 10 + unsigned(c - '0');
      }
    }
  }
  return type && remaining ? Result::Ok : Result::Unsupported;
}

size_t frameLength(Codec codec, const uint8_t* h) {
  if (h[0] != 0xff) return 0;
  if (codec == Codec::Adts) {
    if ((h[1] & 0xf6) != 0xf0 || ((h[2] >> 2) & 15) > 12 || (h[6] & 3)) return 0;
    const unsigned channels = ((h[2] & 1) << 2) | (h[3] >> 6);
    const unsigned n = ((h[3] & 3) << 11) | (unsigned(h[4]) << 3) | (h[5] >> 5);
    return channels >= 1 && channels <= 2 && n > ((h[1] & 1) ? 7u : 9u) ? n : 0;
  }
  const unsigned version = (h[1] >> 3) & 3, index = h[2] >> 4, rate = (h[2] >> 2) & 3;
  if ((h[1] & 0xe6) != 0xe2 || version == 1 || !index || index == 15 || rate == 3) return 0;
  constexpr unsigned high[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
  constexpr unsigned low[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  constexpr unsigned hz[] = {44100, 48000, 32000};
  const auto sampleRate = hz[rate] >> (version == 3 ? 0 : version == 2 ? 1 : 2);
  return (version == 3 ? 144000 * high[index] : 72000 * low[index]) / sampleRate + ((h[2] >> 1) & 1);
}
}  // namespace media::radio::detail
