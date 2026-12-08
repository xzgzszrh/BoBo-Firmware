#include "AuthCallbackMdns.h"

#include <string_view>

namespace apps::authcallback {
namespace {
uint16_t u16(const uint8_t* p) { return (static_cast<uint16_t>(p[0]) << 8) | p[1]; }

bool label(const uint8_t* p, size_t n, std::string_view wanted) {
  if (n != wanted.size()) return false;
  for (size_t i = 0; i < n; ++i) {
    const uint8_t c = p[i] >= 'A' && p[i] <= 'Z' ? p[i] + ('a' - 'A') : p[i];
    if (c != static_cast<uint8_t>(wanted[i])) return false;
  }
  return true;
}

bool name(const uint8_t* p, size_t n, size_t& offset, bool& match) {
  size_t pos = offset;
  size_t wireEnd = 0;
  size_t expanded = 0;
  unsigned labels = 0;
  match = true;
  for (unsigned steps = 0; steps < 64; ++steps) {
    if (pos >= n) return false;
    const unsigned length = p[pos++];
    if ((length & 0xc0) == 0xc0) {
      if (pos >= n) return false;
      const size_t target = ((length & 0x3f) << 8) | p[pos++];
      // DNS compression references an earlier occurrence; backward-only plus
      // the step budget also rejects cycles and adversarial expansion chains.
      if (target < 12 || target >= pos - 2) return false;
      if (wireEnd == 0) wireEnd = pos;
      pos = target;
      continue;
    }
    if ((length & 0xc0) || length > n - pos) return false;
    if (length == 0) {
      offset = wireEnd ? wireEnd : pos;
      match = match && labels == 2;
      return true;
    }
    expanded += length + 1;
    if (expanded > 254) return false;
    const auto wanted = labels == 0 ? std::string_view("homeassistant") : std::string_view("local");
    match = match && labels < 2 && label(p + pos, length, wanted);
    ++labels;
    pos += length;
  }
  return false;
}
}  // namespace

MdnsPacket inspectMdns(const uint8_t* packet, size_t size) {
  if (!packet || size < 12 || size > MDNS_PACKET_MAX) return MdnsPacket::Invalid;
  const uint16_t flags = u16(packet + 2);
  if ((flags & 0x8000) == 0) return MdnsPacket::Other;
  if ((flags & 0x7a0f) != 0) return MdnsPacket::Invalid;  // opcode, TC, RCODE
  const unsigned questions = u16(packet + 4);
  const unsigned records = static_cast<unsigned>(u16(packet + 6)) + u16(packet + 8) + u16(packet + 10);
  if (questions > 8 || records > 64) return MdnsPacket::Invalid;
  size_t pos = 12;
  bool match = false;
  for (unsigned i = 0; i < questions; ++i) {
    if (!name(packet, size, pos, match) || size - pos < 4) return MdnsPacket::Invalid;
    pos += 4;
  }
  bool conflict = false;
  for (unsigned i = 0; i < records; ++i) {
    if (!name(packet, size, pos, match) || size - pos < 10) return MdnsPacket::Invalid;
    const uint16_t type = u16(packet + pos);
    const uint16_t cls = u16(packet + pos + 2) & 0x7fff;
    const bool alive = packet[pos + 4] || packet[pos + 5] || packet[pos + 6] || packet[pos + 7];
    const size_t length = u16(packet + pos + 8);
    pos += 10;
    if (length > size - pos) return MdnsPacket::Invalid;
    if (match && cls == 1 && alive && (type == 1 || type == 28 || type == 5)) {
      if ((type == 1 && length != 4) || (type == 28 && length != 16) || length == 0) return MdnsPacket::Invalid;
      conflict = true;
    }
    pos += length;
  }
  if (pos != size) return MdnsPacket::Invalid;
  return conflict ? MdnsPacket::Conflict : MdnsPacket::Other;
}
}  // namespace apps::authcallback
