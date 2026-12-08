// bobo-hal host backend for <bobo/net_ws.h> (PC unit tests): the test's WsClient (src/ai/WsClient.h, which
// tests compile against their own transport stand-ins) when it is on the include path.
#pragma once

#if __has_include(<ai/WsClient.h>)
#include <ai/WsClient.h>
namespace bobo::net {
using WsClient = ::voice::WsClient;
}  // namespace bobo::net
#endif
