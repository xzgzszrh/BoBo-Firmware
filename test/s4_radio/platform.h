#pragma once
// Offline doubles for ESP/lwIP only. No real socket, resolver, TLS, NVS or device calls.
#include <arpa/inet.h>
#include <net/if.h>
#include <netdb.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define CONFIG_ESP_TLS_USING_MBEDTLS 1
#define CONFIG_MBEDTLS_CERTIFICATE_BUNDLE 1
#define MBEDTLS_SSL_KEEP_PEER_CERTIFICATE
// MALLOC_CAP_*: the ESP32 values, which converted code passes as bobo::mem caps (lib/bobo-hal/host).
constexpr int ESP_OK = 0, MALLOC_CAP_SPIRAM = 1 << 10, MALLOC_CAP_8BIT = 1 << 2, ESP_TLS_AF_INET = 1;
constexpr int ESP_TLS_ERR_SSL_WANT_READ = -1, ESP_TLS_ERR_SSL_WANT_WRITE = -2,
              ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST = 99;
struct mbedtls_x509_time {
  int year, mon, day, hour, min, sec;
};
struct mbedtls_x509_crt {
  mbedtls_x509_time valid_from{2025, 1, 1, 0, 0, 0}, valid_to{2028, 12, 31, 23, 59, 59};
  mbedtls_x509_crt* next = nullptr;
};
struct esp_tls_t {};
using esp_tls_error_handle_t = void*;
struct mbedtls_ssl_context {};
struct esp_netif_t {};
struct IP {
  uint32_t addr;
};
struct esp_netif_ip_info_t {
  IP ip, netmask, gw;
};
struct esp_tls_cfg_t {
  int (*crt_bundle_attach)(void*);
  const char* common_name;
  int addr_family;
  ifreq* if_name;
  bool non_block, skip_common_name;
  int timeout_ms;
};
namespace sim {
struct Platform {
  bool wifi = true, noMem = false, want = false, noCert = false;
  uint32_t ms = 0;
  int64_t epoch = 1767225600;  // 2026-01-01 UTC
  int verify = 0, handshake = 1, dns = 0, opened = 0, sockets = 0, allocations = 0, writes = 0;
  size_t fragment = 2048, at = 0;
  std::string wire, request, host = "audio.example.org", actual = "8.8.8.8";
  std::vector<std::string> answers = {"8.8.8.8"};
  void (*onHandshake)() = nullptr;
  mbedtls_x509_crt leaf{}, issuer{};
};
inline Platform p;
inline void reset() {
  assert(!p.sockets && !p.allocations);
  p = {};
  p.leaf.next = &p.issuer;
}
inline int resolve(const char* host, const char*, const addrinfo* hint, addrinfo** out) {
  ++p.dns;
  assert(host == p.host && hint->ai_family == AF_INET && hint->ai_socktype == SOCK_STREAM);
  static addrinfo infos[2]{};
  static sockaddr_in ips[2]{};
  if (p.answers.empty()) return EAI_NONAME;
  assert(p.answers.size() <= 2);
  for (size_t i = 0; i < p.answers.size(); ++i) {
    ips[i].sin_family = AF_INET;
    ips[i].sin_addr.s_addr = inet_addr(p.answers[i].c_str());
    infos[i].ai_family = AF_INET;
    infos[i].ai_addr = reinterpret_cast<sockaddr*>(&ips[i]);
    infos[i].ai_addrlen = sizeof(sockaddr_storage);  // lwIP netdb.c, not POSIX sockaddr_in size
    infos[i].ai_next = i + 1 < p.answers.size() ? infos + i + 1 : nullptr;
  }
  *out = infos;
  return 0;
}
inline void freeAnswers(addrinfo*) {}
inline int peer(int, sockaddr* address, socklen_t* len) {
  auto& a = *reinterpret_cast<sockaddr_in*>(address);
  a.sin_family = AF_INET;
  a.sin_port = htons(443);
  a.sin_addr.s_addr = inet_addr(p.actual.c_str());
  *len = sizeof(a);
  return 0;
}
}  // namespace sim
#define getaddrinfo sim::resolve
#define freeaddrinfo sim::freeAnswers
#define getpeername sim::peer
inline void* heap_caps_malloc(size_t n, int caps) {
  assert(caps == (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (sim::p.noMem) return nullptr;
  ++sim::p.allocations;
  return malloc(n);
}
inline void heap_caps_free(void* p) {
  if (p) --sim::p.allocations;
  free(p);
}
namespace trustedtime {
inline int64_t trustedNow() { return sim::p.epoch; }
}  // namespace trustedtime
inline int64_t esp_timer_get_time() { return int64_t(sim::p.ms) * 1000; }
inline esp_netif_t* esp_netif_get_default_netif() {
  static esp_netif_t net;
  return &net;
}
inline esp_netif_t* esp_netif_get_handle_from_ifkey(const char* name) {
  assert(!strcmp(name, "WIFI_STA_DEF"));
  return esp_netif_get_default_netif();
}
inline bool esp_netif_is_netif_up(esp_netif_t*) { return sim::p.wifi; }
inline int esp_netif_get_ip_info(esp_netif_t*, esp_netif_ip_info_t* lan) {
  *lan = {{inet_addr("9.10.2.3")}, {inet_addr("255.255.255.0")}, {inet_addr("9.10.2.1")}};
  return 0;
}
inline int esp_netif_get_netif_impl_name(esp_netif_t*, char* name) {
  strcpy(name, "st0");
  return 0;
}
inline int esp_crt_bundle_attach(void*) { return 0; }
inline esp_tls_t* esp_tls_init() {
  static esp_tls_t t;
  assert(!sim::p.sockets++);
  return &t;
}
inline void esp_tls_conn_destroy(esp_tls_t*) { assert(sim::p.sockets-- == 1); }
inline int esp_tls_conn_new_async(const char* host, int len, int port, const esp_tls_cfg_t* cfg, esp_tls_t*) {
  auto& p = sim::p;
  ++p.opened;
  assert(std::string(host, len) == "8.8.8.8" && port == 443 && cfg->common_name == p.host && !cfg->skip_common_name &&
         cfg->non_block && cfg->addr_family == ESP_TLS_AF_INET && !strcmp(cfg->if_name->ifr_name, "st0") &&
         cfg->crt_bundle_attach == esp_crt_bundle_attach && cfg->timeout_ms > 0);
  if (p.onHandshake) p.onHandshake();
  return p.handshake;
}
inline int esp_tls_get_error_handle(esp_tls_t* t, void** err) {
  *err = t;
  return 0;
}
inline int esp_tls_get_and_clear_last_error(void*, int*, int*) { return -999; }
inline int esp_tls_get_conn_sockfd(esp_tls_t*, int* fd) {
  *fd = 9;
  return 0;
}
inline void* esp_tls_get_ssl_context(esp_tls_t*) {
  static mbedtls_ssl_context ssl;
  return &ssl;
}
inline unsigned mbedtls_ssl_get_verify_result(mbedtls_ssl_context*) { return sim::p.verify; }
inline const mbedtls_x509_crt* mbedtls_ssl_get_peer_cert(mbedtls_ssl_context*) {
  return sim::p.noCert ? nullptr : &sim::p.leaf;
}
inline ssize_t esp_tls_conn_write(esp_tls_t*, const char* bytes, size_t n) {
  auto& p = sim::p;
  ++p.writes;
  p.request.assign(bytes, n);
  p.at = 0;
  return ssize_t(n);
}
inline ssize_t esp_tls_conn_read(esp_tls_t*, uint8_t* bytes, size_t cap) {
  auto& p = sim::p;
  if (p.want) return ESP_TLS_ERR_SSL_WANT_READ;
  const size_t n = std::min({cap, p.fragment, p.wire.size() - p.at});
  memcpy(bytes, p.wire.data() + p.at, n);
  p.at += n;
  return ssize_t(n);
}
