// bobo-hal ESP32 backend for <bobo/net_server.h>: the names of Arduino-ESP32's WebServer and DNSServer and of
// links2004's WebSocketsServer, the classes CrossPointWebServer uses today. Nothing is wrapped: the names are
// aliases, so a converted declaration is the object it was. Included at the end of <bobo/net_server.h>.
//
// Forward declarations only, on purpose: PlatformIO's library finder (chain mode) makes every library whose
// header a bobo-hal header includes a dependency of bobo-hal, and links it where bobo-hal is first built. WebServer
// and DNSServer are otherwise found late (from src/network), so including their headers here would move ~60 KB of
// their code forward in the 4.7" link (the same trap as Arduino's Preferences
// library). The sources that call these classes include the library headers themselves, as they always did.
#pragma once

#include <type_traits>

class WebServer;
class WebSocketsServer;
class DNSServer;

namespace bobo::net {
using HttpServer = ::WebServer;
using WsServer = ::WebSocketsServer;
using DnsServer = ::DNSServer;
}  // namespace bobo::net

static_assert(std::is_same_v<bobo::net::HttpServer, WebServer>, "HttpServer is WebServer");
