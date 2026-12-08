// bobo-hal: TLS, the HTTP client and resumable downloads.
// A request brings the link up through the caller's
// Lease (<bobo/net.h>); these classes only move bytes. Companions, split along the firmware's own headers so a
// converted file sees exactly the declarations it saw before: <bobo/net_download.h> (Downloader, files to the
// card) and <bobo/net_https.h> (the https:: request helper of the cloud, apps and MCP).
//
// Types and functions (namespace bobo::net; from the backend, <bobo_backend/net_http.h>)
//   TlsClient      one TLS connection: setCACert(pemRoots) / setCABundle() / setInsecure(), setTimeout(ms),
//                  setAbortCallback(fn) (polled during DNS/TCP/handshake), connect(host, port), aborted(),
//                  write, read (non-blocking: 0 = nothing yet, <0 = broken), available, connected, stop.
//                  (ESP32: freeink::SecureClient - wolfSSL on the 3.97" S3, ESP-IDF esp-tls/mbedTLS on the 4.7" S31)
//   HttpClient     HTTP/1.1 over TlsClient or plain TCP, keep-alive per scheme://host:port: begin(url),
//                  addHeader, setUserAgent (replaces, never appends), setBasicAuth, setTimeout (per socket op),
//                  setFollowRedirects(hops), setAllowRedirectDowngrade, setReuse, setProgressCallback,
//                  GET() / GET(onData, shouldAbort) / POST / sendRequest(method, body, len, onData, shouldAbort) ->
//                  status or -1, getHeader / getHeaders, responseComplete(), aborted(), callbackAborted(), end().
//                  Response bodies stream to onData in 2 KiB stack chunks; getString() only for the buffered form.
//                  (ESP32: freeink::SecureHttpClient, header-only in freeink-sdk SecureNet)
//   FetchOptions{startOffset, redirectToHttp}, FetchSink{write, rewind, progress},
//   FetchResult{status, bytes, total, complete, stopped, aborted}
//   fetch(url, options, configure(HttpClient&, sameOrigin), sink, shouldAbort) -> FetchResult
//                  streaming GET that resumes a body cut short with "Range: bytes=N-" on a fresh connection (up to
//                  20 attempts, 3 in a row without progress), rewinds the sink when a server ignores Range (200),
//                  follows up to 5 redirects. fetchOrigin(url): the scheme://host:port credentials are scoped to.
//                  (ESP32: freeink::fetchResumable / fetchOrigin)
//
// Security behaviour every backend keeps (today's firmware;
// test/bobo_net_host covers the HTTP-level ones):
//   1. https verifies the peer chain AND the host name. Default trust: the Mozilla bundle (ESP-IDF
//      esp_crt_bundle; on wolfSSL the whole chain is checked once against it and a handshake that ended without
//      a trusted verdict is refused). setCACert(roots) trusts exactly those roots and fails closed when they do
//      not load. Pinned root sets: WeRead (lib/WeReadWebApi WeReadTlsRoots::rootFor(host), per host) and the BoBo
//      Cloud support API (src/diagnostics/SupportTrustRoots: ISRG Root X1/X2, DigiCert Global Root G2,
//      GlobalSign R3). BoBo Cloud's other APIs go through https:: (bundle); its media resolve through the pinned
//      wire of 9.
//   2. SNI selects the host; the name is verified separately (never "SNI = authentication").
//   3. Validity dates: wolfSSL rejects a chain outside its dates once the clock is set (after 2025-01-01);
//      WeRead refuses TLS until the clock is calibrated; the media wire checks chain dates against TrustedTime.
//   4. setInsecure() exists for user-run servers only (KOReader sync); the mbedTLS backend has no insecure mode
//      (CONFIG_ESP_TLS_INSECURE off) and still verifies against the bundle.
//   5. Redirects: HttpClient returns every 3xx unless setFollowRedirects(n); following never steps https -> http
//      unless setAllowRedirectDowngrade(true). fetch()/Downloader follow up to 5 hops but send credentials (Basic
//      auth, caller headers such as Authorization) only while the hop stays on the starting scheme://host:port;
//      https -> http only when the caller opts in (redirectToHttp, for payloads already content-encrypted).
//      The support API never follows even a same-origin redirect and never reuses a connection; media resolve
//      treats any 3xx as denied; https:: never follows (esp_http_client open/fetch API).
//   6. https:// only where the caller says so: https:: refuses other schemes, WsClient wss:// only, WeRead
//      refuses non-https URLs, CR/LF, '#', and host names outside [A-Za-z0-9.-]; header names/values with CR/LF
//      are refused (WeRead); the support base URL must be https without userinfo, '?', '#', CR/LF.
//   7. Logs: https:: never logs a URL component, header or payload and runs only after ensureHttpLogPrivacy()
//      installed the tag-scoped log policy; the support transport never logs payload or response; NetworkStartup
//      never logs SSIDs or passwords (test/planner_network, test/bobo_net_host).
//   8. TLS memory: https:: refuses below 12 KiB free / 4 KiB largest internal block; Downloader callers check
//      MIN_TLS_*; mbedTLS objects >= 1 KiB and every allocation while internal RAM < 48 KiB go to PSRAM first,
//      wolfSSL temporaries <= 4 KiB stay internal unless it is short (src/network/TlsMemory) - placement unchanged.
//   9. Media resolve (src/media/RadioWire, BoBoCloud requestMediaSource): compile-time origin; every DNS answer
//      must be a public IPv4 outside the station's subnet and not its gateway; the socket is bound to the Wi-Fi
//      station (never PPP/4G); numeric connect with the DNS name for SNI/SAN; before the single write: verify
//      result, chain dates vs TrustedTime, getpeername() == the pinned address:443, then the caller's permit; the
//      bearer is never sent during the handshake and is wiped after the write.
//  10. wolfSSL: TLS 1.3 with a TLS 1.2 retry only after a failed handshake (never after a TCP failure), X25519 key
//      share, max_fragment_length 2 KiB; esp-tls: IPv4 only, 10 s attempts retried for up to 60 s while the
//      station is joined (the S31's post-association block-ack gap).
//
// SiFli mapping (mbedTLS 2.28 = SiFli-SDK external/mbedtls_228, lwIP 2.1.2 BSD sockets):
//   | bobo::net       | SiFli                                                                                      |
//   |-----------------|--------------------------------------------------------------------------------------------|
//   | TlsClient       | mbedtls_ssl over an lwIP socket (non-blocking recv), mbedtls_ssl_set_hostname = SNI + name  |
//   |                 | check; bundle = Mozilla roots as a resource (mbedtls_x509_crt_parse_der, same list as      |
//   |                 | esp_crt_bundle); setCACert = mbedtls_x509_crt_parse of the PEM set; buffers in PSRAM        |
//   |                 | (platform src/services/net/tls_memory.c); MBEDTLS_HAVE_TIME_DATE on with the RTC clock     |
//   | HttpClient,     | the same header-only SecureHttpClient / fetchResumable code over a SiFli Client (socket +   |
//   | fetch           | TlsClient) - one HTTP implementation for all three chips; the platform's                    |
//   |                 | modules/common/http epd_http_stream is the fallback (GET/POST, cancel, verify flags, no     |
//   |                 | redirects) but has no Range resume or keep-alive                                            |
//   | TLS 1.3         | mbedTLS 2.28 has none: TLS-1.3-only servers (some KOReader sync hosts) fail; SiFli-SDK      |
//   |                 | external/mbedtls (3.x) would add it - open issue in STEP8-NET.md                             |
#pragma once

#include <bobo/hal.h>

#include <bobo_backend/net_http.h>
