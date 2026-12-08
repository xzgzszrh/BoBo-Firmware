#pragma once

#include <cstddef>
#include <cstdint>

namespace apps::authcallback {
inline constexpr size_t MDNS_PACKET_MAX = 1536;
// Legacy-unicast mDNS query: A and AAAA, same name, sent from a temporary port.
inline constexpr uint8_t MDNS_QUERY[] = {0,   0,   0,   0,   0,   2,   0,   0,    0,   0,   0,   0, 13,  'h', 'o',
                                         'm', 'e', 'a', 's', 's', 'i', 's', 't',  'a', 'n', 't', 5, 'l', 'o', 'c',
                                         'a', 'l', 0,   0,   1,   0,   1,   0xc0, 12,  0,   28,  0, 1};
enum class MdnsPacket { Invalid, Other, Conflict };
MdnsPacket inspectMdns(const uint8_t* packet, size_t size);
}  // namespace apps::authcallback
