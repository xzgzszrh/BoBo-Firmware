#include "RadioWire.h"

#include <TrustedTime.h>
#include <esp_crt_bundle.h>
#include <bobo/mem.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_tls.h>
#include <lwip/inet.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include <cstring>
#include <ctime>

namespace media::radio::detail {
void* allocate(size_t bytes) { return bobo::mem::alloc(bytes, bobo::mem::Psram | bobo::mem::Byte); }
void deallocate(void* p) { bobo::mem::free(p); }
uint32_t clockMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

namespace {
// Restrict this first slice to the active Wi-Fi station. Reject even a globally numbered
// on-link subnet/gateway. Bind the TCP socket to that interface rather than falling back to PPP.
esp_netif_t* station(esp_netif_ip_info_t& info) {
  auto* net = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  if (!net || net != esp_netif_get_default_netif() || !esp_netif_is_netif_up(net) ||
      esp_netif_get_ip_info(net, &info) != ESP_OK || !info.ip.addr || !info.netmask.addr || !info.gw.addr)
    return nullptr;
  return net;
}
bool allowed(uint32_t addr, const esp_netif_ip_info_t& lan) {
  return publicV4(ntohl(addr)) && addr != lan.gw.addr && ((addr ^ lan.ip.addr) & lan.netmask.addr) != 0;
}

#if defined(MBEDTLS_SSL_KEEP_PEER_CERTIFICATE)
uint64_t date(int year, int month, int day, int hour, int min, int sec) {
  return (((((uint64_t(year) * 100 + month) * 100 + day) * 100 + hour) * 100 + min) * 100 + sec);
}
uint64_t date(const mbedtls_x509_time& t) { return date(t.year, t.mon, t.day, t.hour, t.min, t.sec); }
#endif
bool authenticated(esp_tls_t* t) {
  const time_t now = trustedtime::trustedNow();
  auto* ssl = static_cast<mbedtls_ssl_context*>(esp_tls_get_ssl_context(t));
  if (!now || !ssl || mbedtls_ssl_get_verify_result(ssl) != 0) return false;
#if defined(MBEDTLS_SSL_KEEP_PEER_CERTIFICATE)
  // The shipping SDK configs can validate a signature/name with HAVE_TIME_DATE disabled. Check
  // the retained peer chain against TrustedTime even there. No session tickets / resumed sessions.
  struct tm utc{};
  if (!gmtime_r(&now, &utc)) return false;
  const auto time = date(utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec);
  const auto* cert = mbedtls_ssl_get_peer_cert(ssl);
  if (!cert) return false;
  for (; cert; cert = cert->next)
    if (time < date(cert->valid_from) || time > date(cert->valid_to)) return false;
  return true;
#else
  return false;
#endif
}

Result resolve(const char* host, const esp_netif_ip_info_t& lan, uint32_t& peer) {
  addrinfo hints{}, *answers = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = AF_INET;
  if (getaddrinfo(host, nullptr, &hints, &answers) != 0 || !answers) return Result::Io;
  bool ok = true;
  for (auto* a = answers; a; a = a->ai_next) {
    // lwIP reports sizeof(sockaddr_storage) even for an IPv4 result on dual-stack builds.
    if (a->ai_family != AF_INET || !a->ai_addr || a->ai_addrlen < sizeof(sockaddr_in) ||
        a->ai_addr->sa_family != AF_INET) {
      ok = false;
      break;
    }
    const auto address = reinterpret_cast<const sockaddr_in*>(a->ai_addr)->sin_addr.s_addr;
    if (!allowed(address, lan)) {
      ok = false;
      break;
    }
    if (!peer) peer = address;
  }
  freeaddrinfo(answers);
  return ok && peer ? Result::Ok : Result::Denied;
}
}  // namespace

Result Wire::open(const char* host) {
#if !CONFIG_ESP_TLS_USING_MBEDTLS || !CONFIG_MBEDTLS_CERTIFICATE_BUNDLE || !defined(MBEDTLS_SSL_KEEP_PEER_CERTIFICATE)
  (void)host;
  return Result::Unsupported;
#else
  if (!trustedtime::trustedNow()) return Result::NotReady;
  esp_netif_ip_info_t lan{};
  auto* net = station(lan);
  if (!net) return Result::Io;
  if (!tls) {
    const auto rc = resolve(host, lan, peer);
    if (rc != Result::Ok) return rc;
    if (station(lan) != net) return Result::Denied;
    tls = esp_tls_init();
    if (!tls) return Result::NoSpace;
    started = clockMs();
  }
  if (clockMs() - started >= 4500) return Result::Io;
  struct ifreq iface{};
  if (!allowed(peer, lan) || esp_netif_get_netif_impl_name(net, iface.ifr_name) != ESP_OK || !iface.ifr_name[0])
    return Result::Denied;
  char numeric[INET_ADDRSTRLEN];
  if (!inet_ntop(AF_INET, &peer, numeric, sizeof(numeric))) return Result::Denied;

  // SecureClient::connect(host) resolves again, and connect(IPAddress) loses the TLS identity.
  // Use the installed ESP-IDF backend on BOTH chips: numeric TCP destination, DNS SNI/SAN, public CA.
  esp_tls_cfg_t cfg{};
  cfg.crt_bundle_attach = esp_crt_bundle_attach;
  cfg.common_name = host;
  cfg.addr_family = ESP_TLS_AF_INET;
  cfg.if_name = &iface;
  cfg.non_block = true;  // read() returns WANT_READ rather than stalling the audio worker
  cfg.timeout_ms = 4500;
  auto* t = static_cast<esp_tls_t*>(tls);
  const auto connected = esp_tls_conn_new_async(numeric, strlen(numeric), 443, &cfg, t);
  if (!connected) return Result::Busy;
  if (connected != 1) {
    // Retry a failed TCP connect, not an unknown/failed security handshake.
    esp_tls_error_handle_t err = nullptr;
    int code = 0, flags = 0;
    const bool offline =
        esp_tls_get_error_handle(t, &err) == ESP_OK && err &&
        esp_tls_get_and_clear_last_error(err, &code, &flags) == ESP_ERR_ESP_TLS_FAILED_CONNECT_TO_HOST && !flags;
    return offline ? Result::Io : Result::Denied;
  }
  return Result::Ok;  // the final peer/time checks below are inseparable from sending the GET
#endif
}
Result Wire::send(const char* request, size_t bytes, SystemOutput& auth, uint32_t run, MediaRef ref) {
  auto* t = static_cast<esp_tls_t*>(tls);
  int fd = -1;
  sockaddr_in actual{};
  socklen_t len = sizeof(actual);
  esp_netif_ip_info_t lan{};
  if (!t || !station(lan) || !allowed(peer, lan) || esp_tls_get_conn_sockfd(t, &fd) != ESP_OK || fd < 0 ||
      getpeername(fd, reinterpret_cast<sockaddr*>(&actual), &len) || len != sizeof(actual) ||
      actual.sin_family != AF_INET || actual.sin_port != htons(443) || actual.sin_addr.s_addr != peer ||
      !authenticated(t))
    return Result::Denied;
  // Final admission AFTER all blocking setup/peer checks. An already admitted write may be in
  // flight at revoke; revoke fences the sink immediately and prevents any subsequent GET.
  const auto permit = auth.permitRequest(run, ref);
  if (permit != Result::Ok) return permit;
  return esp_tls_conn_write(t, request, bytes) == static_cast<ssize_t>(bytes) ? Result::Ok : Result::Io;
}
Result Wire::read(uint8_t* dst, size_t capacity, size_t& bytes) {
  bytes = 0;
  const auto rc = esp_tls_conn_read(static_cast<esp_tls_t*>(tls), dst, capacity);
  if (rc == ESP_TLS_ERR_SSL_WANT_READ || rc == ESP_TLS_ERR_SSL_WANT_WRITE) return Result::Busy;
  if (rc < 0) return Result::Io;
  bytes = size_t(rc);
  return Result::Ok;
}
void Wire::close() {
  if (tls) esp_tls_conn_destroy(static_cast<esp_tls_t*>(tls));
  tls = nullptr;
  peer = 0;
}
}  // namespace media::radio::detail
