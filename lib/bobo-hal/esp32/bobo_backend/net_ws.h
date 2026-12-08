// bobo-hal ESP32 backend for <bobo/net_ws.h>: WsClient is the firmware's voice::WsClient (src/ai/WsClient,
// esp_transport_ssl), unchanged. Included at the end of <bobo/net_ws.h>; firmware sources only.
#pragma once

#include <ai/WsClient.h>

#include <type_traits>

namespace bobo::net {
using WsClient = ::voice::WsClient;
}  // namespace bobo::net

static_assert(std::is_same_v<bobo::net::WsClient, voice::WsClient>, "WsClient is voice::WsClient");
