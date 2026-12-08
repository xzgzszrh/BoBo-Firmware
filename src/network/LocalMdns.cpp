#include "LocalMdns.h"

#include <Arduino.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <lwip/sockets.h>
#include <mdns.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

#include "apps/AuthCallbackLease.h"
#include "apps/AuthCallbackMdns.h"
#include "apps/AuthCallbackParser.h"
#include <bobo/time.h>
namespace localmdns {
namespace {
using namespace apps::authcallback;
constexpr uint32_t PROBE_MS = 1100;
constexpr uint32_t QUERY_MS = 400;
constexpr uint32_t MONITOR_MS = 1000;
Lease lease;
bool initialized = false;
bool auth = false;

struct Probe {
  esp_netif_t* netif = nullptr;
  uint32_t address = 0;
  int index = 0;
  int ipv4 = -1;
  int ipv6 = -1;
  uint32_t lastQuery = 0;
  char responderName[32]{};
#if CONFIG_LWIP_IPV6
  esp_ip6_addr_t ownV6[CONFIG_LWIP_IPV6_NUM_ADDRESSES]{};
  int v6Count = 0;
#endif
  // One extra byte distinguishes an oversized datagram from a full-size one.
  uint8_t packet[MDNS_PACKET_MAX + 1]{};

  ~Probe() {
    if (ipv4 >= 0) lwip_close(ipv4);
    if (ipv6 >= 0) lwip_close(ipv6);
  }

  bool bindDevice(int fd) {
    ifreq device{};
    return esp_netif_get_netif_impl_name(netif, device.ifr_name) == ESP_OK &&
           lwip_setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, &device, sizeof(device)) == 0 &&
           lwip_fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
  }

  bool begin() {
    netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip{};
    if (!netif || esp_netif_get_ip_info(netif, &ip) != ESP_OK) return false;
    address = ip.ip.addr;
    index = esp_netif_get_netif_impl_index(netif);
    ipv4 = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (ipv4 < 0 || !bindDevice(ipv4)) return false;
    sockaddr_in local{};
    local.sin_family = AF_INET;
    local.sin_addr.s_addr = address;
    const uint8_t ttl = 255;
    if (lwip_bind(ipv4, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0 ||
        lwip_setsockopt(ipv4, IPPROTO_IP, IP_MULTICAST_IF, &local.sin_addr, sizeof(local.sin_addr)) != 0 ||
        lwip_setsockopt(ipv4, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) != 0)
      return false;
#if CONFIG_LWIP_IPV6
    esp_ip6_addr_t linkLocal{};
    if (esp_netif_get_ip6_linklocal(netif, &linkLocal) == ESP_OK) {
      v6Count = esp_netif_get_all_ip6(netif, ownV6);
      ipv6 = lwip_socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
      if (ipv6 < 0 || !bindDevice(ipv6)) return false;
      sockaddr_in6 local6{};
      local6.sin6_family = AF_INET6;
      local6.sin6_scope_id = index;
      std::memcpy(&local6.sin6_addr, linkLocal.addr, 16);
      const int hops = 255;
      if (lwip_bind(ipv6, reinterpret_cast<sockaddr*>(&local6), sizeof(local6)) != 0 ||
          lwip_setsockopt(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_IF, &index, sizeof(index)) != 0 ||
          lwip_setsockopt(ipv6, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &hops, sizeof(hops)) != 0)
        return false;
    }
#endif
    return true;
  }

  bool query() {
    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(5353);
    dest.sin_addr.s_addr = htonl(0xe00000fbu);
    if (lwip_sendto(ipv4, MDNS_QUERY, sizeof(MDNS_QUERY), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&dest),
                    sizeof(dest)) != sizeof(MDNS_QUERY))
      return false;
#if CONFIG_LWIP_IPV6
    if (ipv6 >= 0) {
      sockaddr_in6 dest6{};
      dest6.sin6_family = AF_INET6;
      dest6.sin6_port = htons(5353);
      dest6.sin6_scope_id = index;
      auto* bytes = reinterpret_cast<uint8_t*>(&dest6.sin6_addr);
      bytes[0] = 0xff;
      bytes[1] = 2;
      bytes[15] = 0xfb;
      if (lwip_sendto(ipv6, MDNS_QUERY, sizeof(MDNS_QUERY), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&dest6),
                      sizeof(dest6)) != sizeof(MDNS_QUERY))
        return false;
    }
#endif
    lastQuery = bobo::time::millis();
    return true;
  }

  int receive(int fd, bool ignoreSelf) {
    if (fd < 0) return 0;
    sockaddr_storage source{};
    socklen_t length = sizeof(source);
    const int size =
        lwip_recvfrom(fd, packet, sizeof(packet), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&source), &length);
    if (size < 0) return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? 0 : BOBO_AUTH_ERR_NETWORK;
    bool self = false;
    uint16_t port = 0;
    if (source.ss_family == AF_INET && length >= sizeof(sockaddr_in)) {
      const auto* v4 = reinterpret_cast<const sockaddr_in*>(&source);
      port = ntohs(v4->sin_port);
      self = v4->sin_addr.s_addr == address;
#if CONFIG_LWIP_IPV6
    } else if (source.ss_family == AF_INET6 && length >= sizeof(sockaddr_in6)) {
      const auto* v6 = reinterpret_cast<const sockaddr_in6*>(&source);
      port = ntohs(v6->sin6_port);
      for (int i = 0; i < v6Count; ++i) {
        self = self || std::memcmp(&v6->sin6_addr, ownV6[i].addr, 16) == 0;
      }
#endif
    }
    if (port != 5353 || (ignoreSelf && self)) return 0;
    const auto parsed = inspectMdns(packet, static_cast<size_t>(size));
    if (parsed == MdnsPacket::Conflict) return BOBO_AUTH_ERR_CONFLICT;
    return parsed == MdnsPacket::Invalid ? BOBO_AUTH_ERR_NETWORK : 0;
  }

  int receive(bool ignoreSelf) {
    const int first = receive(ipv4, ignoreSelf);
    return first < 0 ? first : receive(ipv6, ignoreSelf);
  }
};
// Only the lease owner accesses this object. One ~1.8 KiB allocation per login,
// never one per packet; destructor closes even partially initialized sockets.
std::unique_ptr<Probe> probe;

bool take(const void* owner) {
  if (!lease.acquire(owner)) return false;
  char hostname[MDNS_NAME_BUF_LEN]{};
  // Do not adopt or free an out-of-tree responder with an existing hostname.
  if (mdns_hostname_get(hostname) == ESP_OK) {
    lease.release(owner);
    return false;
  }
  return true;
}

bool start(const char* hostname) {
  // mdns_init is idempotent. All in-tree users must use this lease; the public
  // API cannot detect an externally initialized, still unnamed responder.
  initialized = true;
  if (mdns_init() != ESP_OK) {
    // Both installed implementations unwind partial init themselves.
    initialized = false;
    return false;
  }
  return mdns_hostname_set(hostname) == ESP_OK;
}
}  // namespace

void release(const void* owner) {
  if (!lease.owns(owner)) return;
  probe.reset();
  if (initialized) {
    mdns_free();
    initialized = false;
  }
  auth = false;
  lease.release(owner);
}

bool acquireBobo(const void* owner) {
  if (lease.owns(owner)) return !auth;
  if (!take(owner)) return false;
  if (start("bobo")) return true;
  release(owner);
  return false;
}

int acquireAuth(const void* owner) {
  if (!take(owner)) return BOBO_AUTH_ERR_BUSY;
  auth = true;
  probe = makeUniqueNoThrow<Probe>();
  if (!probe) {
    LOG_ERR("AUTH", "mDNS workspace allocation failed");
    release(owner);
    return BOBO_AUTH_ERR_INTERNAL;
  }
  if (!probe->begin() || !probe->query()) {
    release(owner);
    return BOBO_AUTH_ERR_NETWORK;
  }
  const uint32_t startAt = bobo::time::millis();
  // No SDK search objects: unlike mdns_query[_async], these sockets can be
  // cancelled at any point. Three A+AAAA queries, at most 220 packet reads.
  for (unsigned tick = 0; tick < PROBE_MS / 10 && bobo::time::millis() - startAt < PROBE_MS; ++tick) {
    const int incoming = probe->receive(false);
    if (incoming < 0) {
      release(owner);
      return incoming;
    }
    if (bobo::time::millis() - probe->lastQuery >= QUERY_MS && !probe->query()) {
      release(owner);
      return BOBO_AUTH_ERR_NETWORK;
    }
    bobo::time::delay(10);
  }
  esp_netif_ip_info_t current{};
  if (!esp_netif_is_netif_up(probe->netif) || esp_netif_get_ip_info(probe->netif, &current) != ESP_OK ||
      current.ip.addr != probe->address || esp_netif_get_netif_impl_index(probe->netif) != probe->index) {
    release(owner);
    return BOBO_AUTH_ERR_NETWORK;
  }
  uint32_t random[2];
  esp_fill_random(random, sizeof(random));
  snprintf(probe->responderName, sizeof(probe->responderName), "bobo-auth-%08lx%08lx",
           static_cast<unsigned long>(random[0]), static_cast<unsigned long>(random[1]));
  // A self-hosted name advertises every interface IPv6 address as well. A
  // delegated address list restricts the callback name to the IPv4 listener,
  // even after later GOT_IP6 events. The primary name is temporary and random.
  mdns_ip_addr_t address{};
  address.addr.type = ESP_IPADDR_TYPE_V4;
  address.addr.u_addr.ip4.addr = probe->address;
  if (!start(probe->responderName) || mdns_delegate_hostname_add("homeassistant", &address) != ESP_OK) {
    release(owner);
    return BOBO_AUTH_ERR_INTERNAL;
  }
  // Never substitute another callback name. Conflicts are detected by the
  // fixed-name probe, since IDF does not arbitrate delegated-host collisions.
  const int ready = checkAuth(owner);
  if (ready < 0) release(owner);
  return ready;
}

int checkAuth(const void* owner) {
  if (!lease.owns(owner) || !auth || !initialized || !probe) return BOBO_AUTH_ERR_INTERNAL;
  char hostname[MDNS_NAME_BUF_LEN]{};
  if (mdns_hostname_get(hostname) != ESP_OK) return BOBO_AUTH_ERR_INTERNAL;
  if (std::strcmp(hostname, probe->responderName) != 0) return BOBO_AUTH_ERR_CONFLICT;
  if (!mdns_hostname_exists("homeassistant")) return BOBO_AUTH_ERR_INTERNAL;
  const int incoming = probe->receive(true);
  if (incoming < 0) return incoming;
  if (bobo::time::millis() - probe->lastQuery >= MONITOR_MS && !probe->query()) return BOBO_AUTH_ERR_NETWORK;
  return 0;
}
}  // namespace localmdns
