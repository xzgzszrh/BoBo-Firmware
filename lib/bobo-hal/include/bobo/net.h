// bobo-hal: the network service - which link carries the internet, and who needs it.
// The pieces that ride on it are their
// own headers: <bobo/net_wifi.h> (the Wi-Fi station / access point: the picker, the file-transfer page, status
// lines), <bobo/net_http.h> (TLS, HTTP client, resumable downloads, the HTTPS request helper), <bobo/net_ws.h>
// (WebSocket client), <bobo/net_server.h> (HTTP + WebSocket server of the LAN file transfer).
//
// The radio is up only while something needs it. Every user of the network holds a Lease - a page while it is
// in front, a job or a transfer while it runs. When the last lease ends the link lingers, then the whole link
// is powered off. This is BoBo's existing "Wi-Fi lease" (src/NetworkStartup, NetworkStartup::WifiLease), and
// every backend keeps its rules exactly:
//   Lease(hold = true, user = false)   holding keeps a link that is up from going down; it does not bring one up.
//                                      user: a feature the user started (a chat, an app, the open book's
//                                      chapters): like a tap it waits out no backoff, resumes a paused search and
//                                      gets the user's linger. Leases taken on the UI task always count as user.
//   lease.connect() -> ConnectResult  holds, asks for the saved network, never blocks (the radio's own task
//                                      joins): Connected / Connecting / Started (a join begins on the radio's
//                                      task) / Backoff (waiting out a retry delay) / Unavailable (picker open,
//                                      background search paused, no saved network, access-point mode) / Failed.
//   lease.wait(timeoutMs, cancelled)  worker tasks: connect(), then poll every 100 ms; true once Connected,
//                                      false on Unavailable, on *cancelled, or after timeoutMs.
//   release() / destructor             the count drops; the linger counts from now. Non-copyable, no allocation.
//   linger after the last lease        a user's session: the 设置 › 网络 › Wi-Fi 保持连接 setting (30 s, 2, 5,
//                                      15 min; at least 2 min while the user touched the device in the last 2
//                                      min); background work alone: 5 s. Then: SNTP stopped, the kept-alive HTTPS
//                                      connection closed, the station leaves the AP, the stack is drained, the
//                                      radio is switched off. shutdown() asks for that now, once leases let go.
//   retries while no saved network answers: at once, 15 s, 30 s, 1 min, then every 5 min (15 s apart in a
//                                      user's session); one attempt = a direct join on the remembered AP/channel
//                                      (5 s), then a full scan; an attempt expires after 15 s. After 10 min
//                                      without reaching any saved network, background work stops bringing the
//                                      radio up (autoReconnectPaused()) until a user's request.
//   one background job at a time       tryJob()/JobSlot: refused while an Exclusive session runs, while the
//                                      reader needs the RAM (readerBusyFor/readerDone), or when internal RAM is
//                                      short (backgroundHeapOk: largest block >= stack + 4 KiB, free >= stack +
//                                      28 KiB, + 42 KiB when the radio is still off). keepWindow(): a job waiting
//                                      behind another keeps the link from idling off.
//   Exclusive                          a session that must not share the link with background TLS (the voice
//                                      chat): no job starts, a running one gets up to 10 s to finish, nothing is
//                                      kept alive meanwhile.
//   Transfer                           a transfer in progress: full CPU speed and no radio power save (every round
//                                      trip would otherwise wait for a beacon); busy() stays true 2 s after the
//                                      last one ends, so a burst of requests does not flap the clock.
//   radioGeneration()                  changes whenever the link comes up: a connection cached in an earlier
//                                      session is dead and must not be reused.
// The link itself is the device's setting (Wi-Fi or 4G, 设置 › 网络), not a per-lease choice: an earlier draft's
// acquire(Link preferred, timeout) became the RAII Lease above because that is what BoBo does today (no
// allocation, no handle to leak, one rule set for every caller).
//
// Types (from the backend, <bobo_backend/net_types.h>): ConnectResult (enumerators above), Lease, Transfer,
// JobSlot(waitMs, const std::atomic<bool>* cancelled = nullptr) with held(), Exclusive(const std::atomic<bool>*
// cancelled = nullptr). All four classes are non-copyable RAII objects without heap allocation.
//
// Functions (namespace bobo::net, defined by the backend in <bobo_backend/net.h>; like <bobo/storage.h> the
// interface does not declare them, so the host backend can forward to whatever a test provides):
//   state (lock-free, no driver call; safe on every main-loop pass)
//     Link active()                  the link that carries the internet now (None: offline)
//     bool online()                  the internet is reachable: Wi-Fi joined or the 4G link up
//     bool radioOn()                 a radio is up (Wi-Fi or 4G)
//     bool busy()                    a join or a Transfer runs, or one ended < 2 s ago (CPU guard)
//     uint32_t radioGeneration()     see above
//     bool userConnecting()          a join the user asked for is in progress (status captions)
//     bool autoReconnectPaused()     no saved network for 10 min: background joins paused
//     bool backgroundAllowed()       online mode, a network saved, search not paused
//     bool keepJoinedWanted()        一直连接 applies: the main loop holds a lease while the screen is on
//   requests
//     ConnectResult request()        a user's request (a tap, a page that needs the network): resumes a paused
//                                    search, joins the saved network at once without blocking; the link then
//                                    lingers the user's time. (ESP32: NetworkStartup::initWifi)
//     void noteUserRequest()         the same bookkeeping without a join
//     bool due(lastMs, intervalMs)   a periodic job last done at lastMs (0 = never) is due: overdue, or past half
//                                    its interval while online (it shares the window instead of opening one)
//   background jobs
//     bool backgroundHeapOk(stack), bool tryJob(stack), void endJob(), void keepWindow(), bool exclusive(),
//     void readerBusyFor(ms), void readerDone(), bool readerBusy()          (see "one background job" above)
//   system (main loop, power)
//     void tick()                    main loop, cheap: keeps the radio's task running while there is radio work
//     void shutdown()                the link down once the leases and the picker let go; returns at once
//     void shutdown(GfxRenderer&)    the same (the pages' older spelling; the renderer is not used)
//     void halt()                    deep sleep is next: no more radio work
//     void radioOffNow()             after halt(): leave the AP, drain the IP stack, radio off
//     void logStatus()               one status line (serial NETWORK_STATUS)
//     void prepare(GfxRenderer&)     frees render caches when RAM is short, before a link comes up
//
// Backends
//   ESP32 (lib/bobo-hal/esp32/bobo_backend/net*.h): src/NetworkStartup.cpp itself - Lease IS
//     NetworkStartup::WifiLease, every function the NetworkStartup call of the same meaning, always inlined, so a
//     converted call site compiles to the call it replaced. Only firmware sources under src/ include this header
//     (it reaches src/NetworkStartup.h); libraries under lib/ keep their weak NetworkStartup declarations.
//   SiFli (bobo-sifli hal backend): RT-Thread WLAN (rt_wlan_* through the platform's wlan_service, AIC8800 on
//     SDIO1, firmware built in, module power on PA9), lwIP 2.1.2, Bluetooth PAN as the second uplink (the
//     platform's network.c route: WLAN first, PAN when WLAN is down). The policy above is BoBo's, not the
//     platform's: its own auto-connect (15/30/60 s scans) stays off and BoBo's rules drive joins. Mapping:
//       | bobo::net                  | ESP32 (NetworkStartup)                        | SiFli                                        |
//       |----------------------------|-----------------------------------------------|----------------------------------------------|
//       | Lease hold/release         | ++/--wifiUsers under wifiControl              | same counter; while > 0 or lingering, a      |
//       |                            |                                               | power constraint blocks DEEP (no             |
//       |                            |                                               | wlan_service_suspend)                        |
//       | connect()/wait()           | radio task: WiFi.begin(direct or scan)        | wlan_service_connect(saved), worker thread   |
//       | link off after linger      | esp_sntp_stop, mcp::closeIdle, WiFi.mode(OFF) | sntp stop, close kept-alive, wlan_service_   |
//       |                            |                                               | suspend() (SDIO clock off, PA9 low)          |
//       | Transfer                   | esp_wifi_set_ps(NONE) + CPU guard busy()      | wlan_service_set_powersave(0), rt_pm_request |
//       |                            |                                               | (PM_SLEEP_MODE_IDLE), HIGH_SPEED run mode    |
//       | radioGeneration()          | ++ on every radio-up / station restart        | network_snapshot().generation                |
//       | active()                   | cellular::selected()/online(), WiFi.status()  | network_snapshot(&s): s.source NETWORK_WIFI  |
//       |                            |                                               | = Wifi, NETWORK_PAN = BtPan; not ready = None|
//       | halt()/radioOffNow()       | deep sleep: stop radio work, quiesce, OFF     | wlan_service_suspend() before DEEP/STANDBY   |
//   Host (lib/bobo-hal/host, PC tests): when the test has a <NetworkStartup.h> on its include path (the real
//     src/NetworkStartup.h, or a test's stand-in), every bobo::net name forwards to it (templates, so a
//     stand-in needs only what its code under test calls - the storage backend's rule); test/bobo_net_host runs
//     the real NetworkStartup.cpp this way. Without one: declarations, and bobo_hal_host.cpp's weak defaults
//     (an always-online link that counts leases and transfers in bobo::net::host).
// The wrappers add no allocation, copy or lock of their own.
#pragma once

#include <bobo/hal.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

class GfxRenderer;

namespace bobo::net {

// What carries the internet. Cellular = the optional 4G module (Metalio E-Ink 4); BtPan = Bluetooth PAN
// through a phone (SiFli).
enum class Link : uint8_t { None = 0, Wifi = 1, BtPan = 2, Cellular = 3 };

}  // namespace bobo::net

#include <bobo_backend/net_types.h>
#include <bobo_backend/net.h>
