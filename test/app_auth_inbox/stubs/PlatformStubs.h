#pragma once

// Host-only SDK declarations. Every socket below is implemented in memory by
// test_platform.cpp; this suite never calls the host network stack.
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>

#define CONFIG_LWIP_IPV6 1
#define CONFIG_LWIP_IPV6_NUM_ADDRESSES 8
#ifndef LWIP_SO_LINGER
#define LWIP_SO_LINGER 1
#endif
using esp_err_t = int;
inline constexpr int ESP_OK = 0;
inline constexpr int ESP_FAIL = -1;
inline constexpr int ESP_ERR_INVALID_STATE = 0x103;
inline constexpr int ESP_IPADDR_TYPE_V4 = 0;
inline constexpr int ESP_IPADDR_TYPE_V6 = 6;
struct esp_ip4_addr_t {
  uint32_t addr;
};
struct esp_ip6_addr_t {
  uint32_t addr[4];
  uint8_t zone;
};
struct esp_ip_addr_t {
  union {
    esp_ip4_addr_t ip4;
    esp_ip6_addr_t ip6;
  } u_addr;
  uint8_t type;
};
struct esp_netif_ip_info_t {
  esp_ip4_addr_t ip, netmask, gw;
};
struct esp_netif_t {
  int index;
};
using esp_netif_find_predicate_t = bool (*)(esp_netif_t*, void*);
esp_netif_t* esp_netif_get_handle_from_ifkey(const char*);
esp_err_t esp_netif_get_ip_info(esp_netif_t*, esp_netif_ip_info_t*);
int esp_netif_get_netif_impl_index(esp_netif_t*);
esp_err_t esp_netif_get_netif_impl_name(esp_netif_t*, char*);
bool esp_netif_is_netif_up(esp_netif_t*);
esp_netif_t* esp_netif_find_if(esp_netif_find_predicate_t, void*);
esp_err_t esp_netif_get_ip6_linklocal(esp_netif_t*, esp_ip6_addr_t*);
int esp_netif_get_all_ip6(esp_netif_t*, esp_ip6_addr_t[]);
void esp_fill_random(void*, size_t);

using esp_event_base_t = const char*;
inline constexpr char WIFI_EVENT[] = "wifi";
inline constexpr char IP_EVENT[] = "ip";
inline constexpr int WIFI_EVENT_STA_DISCONNECTED = 1;
inline constexpr int IP_EVENT_STA_LOST_IP = 2;
inline constexpr int IP_EVENT_STA_GOT_IP = 3;
inline constexpr int ESP_EVENT_ANY_ID = -1;
using esp_event_handler_instance_t = void*;
using esp_event_handler_t = void (*)(void*, esp_event_base_t, int32_t, void*);
esp_err_t esp_event_handler_instance_register(esp_event_base_t, int32_t, esp_event_handler_t, void*,
                                              esp_event_handler_instance_t*);
esp_err_t esp_event_handler_instance_unregister(esp_event_base_t, int32_t, esp_event_handler_instance_t);

enum wifi_mode_t { WIFI_MODE_NULL, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA };
esp_err_t esp_wifi_get_mode(wifi_mode_t*);
inline constexpr int WL_CONNECTED = 3;
struct WiFiClass {
  int status();
};
inline WiFiClass WiFi;
uint32_t millis();
void delay(uint32_t);
namespace bobo::time {  // bobo::time: this test's clock (test_platform.cpp)
inline unsigned long millis() { return ::millis(); }
inline void delay(uint32_t ms) { ::delay(ms); }
}  // namespace bobo::time
#define LOG_ERR(...) ((void)0)

inline constexpr size_t MDNS_NAME_BUF_LEN = 65;
struct mdns_ip_addr_t {
  esp_ip_addr_t addr;
  mdns_ip_addr_t* next;
};
esp_err_t mdns_init();
void mdns_free();
esp_err_t mdns_hostname_set(const char*);
esp_err_t mdns_hostname_get(char*);
esp_err_t mdns_delegate_hostname_add(const char*, const mdns_ip_addr_t*);
bool mdns_hostname_exists(const char*);

int lwip_socket(int, int, int);
int lwip_close(int);
int lwip_fcntl(int, int, int);
int lwip_setsockopt(int, int, int, const void*, socklen_t);
int lwip_bind(int, const sockaddr*, socklen_t);
int lwip_listen(int, int);
int lwip_accept(int, sockaddr*, socklen_t*);
int lwip_getsockname(int, sockaddr*, socklen_t*);
int lwip_recv(int, void*, size_t, int);
int lwip_send(int, const void*, size_t, int);
int lwip_recvfrom(int, void*, size_t, int, sockaddr*, socklen_t*);
int lwip_sendto(int, const void*, size_t, int, const sockaddr*, socklen_t);
