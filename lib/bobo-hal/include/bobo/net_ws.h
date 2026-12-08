// bobo-hal: the WebSocket client: the AI
// voice sessions (src/ai: RealtimeBackend, XiaozhiBackend). The server side, for the LAN file transfer, is
// <bobo/net_server.h>.
//
// WsClient (from the backend, <bobo_backend/net_ws.h>), RFC 6455 client side over TLS:
//   connect(url, headers, timeoutMs, const std::atomic<bool>* cancel = nullptr) -> bool
//                 url wss://host[:port]/path?query only; headers = extra lines, each ending "\r\n". TCP + TLS
//                 are retried in growing attempts (4 s, 6 s, 9 s ...) within timeoutMs until *cancel; a refused
//                 upgrade (not 101, or a wrong Sec-WebSocket-Accept) is the server's answer and is not retried.
//                 The peer is verified against the certificate bundle with its host name (as <bobo/net_http.h>).
//   sendText(data, len), sendBinary(data, len)  one masked frame each (random mask per frame), never fragmented
//   poll(timeoutMs, Handler handler, void* ctx) waits up to timeoutMs for a frame and reads it completely;
//                 handler(ctx, binary, data, len) once per complete message, data valid only during the call
//                 (text messages are NUL-terminated); answers pings; false once closed or broken.
//   close(), connected()
//   Messages are assembled in one PSRAM buffer that grows to the largest message seen (max 512 KiB; the 32 KiB
//   realtime audio deltas fit); the upgrade response may be up to 8 KiB (StepFun answers with 1.1 KiB of
//   headers). Not thread-safe: one task connects, sends and polls.
//
// Backends
//   ESP32: src/ai/WsClient (voice::WsClient) on ESP-IDF esp_transport_ssl + esp_crt_bundle_attach; the TLS
//          allocations follow src/network/TlsMemory (useExternalTlsMemory()).
//   SiFli: the same RFC 6455 framing over TlsClient (mbedTLS 2.28 on an lwIP socket); esp_transport_poll_read
//          becomes select() on the socket plus mbedtls_ssl_get_bytes_avail(); the mask nonce and
//          Sec-WebSocket-Key from the HAL RNG (bf0_hal_rng); SHA-1 for the accept check from mbedTLS.
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/net_ws.h>
