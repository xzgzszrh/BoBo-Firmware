#pragma once

#include <cstdint>

namespace apps::authcallback {
// Arguments here are host-byte-order. Reject public, loopback, multicast and
// off-subnet peers; neither UPnP nor routing/NAT configuration is ever changed.
inline bool privateAddress(uint32_t ip) {
  return (ip & 0xff000000u) == 0x0a000000u || (ip & 0xfff00000u) == 0xac100000u || (ip & 0xffff0000u) == 0xc0a80000u ||
         (ip & 0xffff0000u) == 0xa9fe0000u;
}
inline bool lanAddress(uint32_t ip, uint32_t mask) {
  const uint32_t host = ~mask;
  return privateAddress(ip) && host > 1 && host < 0x01000000u && (host & (host + 1)) == 0 && (ip & host) != 0 &&
         (ip & host) != host;
}
inline bool lanPeer(uint32_t peer, uint32_t local, uint32_t mask) {
  return lanAddress(local, mask) && lanAddress(peer, mask) && peer != local && (peer & mask) == (local & mask);
}
}  // namespace apps::authcallback
