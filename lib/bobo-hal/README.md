# bobo-hal

BoBoOS hardware abstraction layer: one interface (`include/bobo/*.h`), one backend per target, chosen by
the build. See the board repository for the RT-Thread backend.

## SiFli builds this repository as it is

The SiFli SF32LB57 port (bobo-sifli) compiles this repository at the commit its `app/fwsrc.lock` pins, exported
unchanged - no staged or build-time patches. So:

- A shared-code change for SiFli is made here, and bobo-sifli moves its pin (`tools/build-unified.ps1 -Bump`).
- A platform difference inside shared code is written here: `BOBO_PLATFORM_SIFLI`, `BOBO_DISPLAY_INK4` (SiFli's
  16-level reader page), `bobo::input::caps()` (e.g. `aiKey`), the backends' capability constants
  (`bobo::audio::kHasSpeaker` ...). Every line under such a check must be a no-op on the ESP32 boards.
- An app-level step that is not hardware goes into `src/app/SharedApp.h` (`bobo::app`), which `src/main.cpp` and
  bobo-sifli's entry both call - never into one entry only, or the other board silently lacks the feature.
- Build both: an ESP32 board and the SiFli image (bobo-sifli `tools/build-unified.ps1 -Version N`; compare its
  stub list `app/gen/unported_stubs.S` with the previous image's).

| Header | Contents | ESP32 backend (`esp32/bobo_backend/`) |
|---|---|---|
| `bobo/os.h` | tasks, delays, notifications, mutex, semaphore, queue, `now_ms/now_us` | FreeRTOS / `esp_timer` / Arduino `millis()` |
| `bobo/mem.h` | `alloc/calloc/realloc/free` by capability, heap statistics | `heap_caps_*`; `bobo::mem::Psram == MALLOC_CAP_SPIRAM` etc. |
| `bobo/log.h` | `LOG_ERR/LOG_INF/LOG_DBG` (+ `BOBO_LOGx`) without Arduino.h | `logPrintf` in `lib/Logging/Logging.cpp` |
| `bobo/time.h` | UTC wall clock, `Stopwatch` | newlib `time()` / `settimeofday()` |
| `bobo/display.h` | the e-paper panel: `caps/frame(Format)/prepare/submit(Waveform, dirty[], n, wait)/waitIdle/sleep/lastStats` (free functions, no panel object) | `HalDisplay` (`::display`): 1-bit frame, `displayBuffer/displayBufferAsync`; `Waveform` = `HalDisplay::RefreshMode` values and type; Gray4 / `prepare()` / `lastStats()` come with the 4.7" display series |
| `bobo/storage.h` (+ `storage_fwd.h`) | files and directories on the card (and an `Internal` volume): `open/openFileForRead/Write/exists/mkdir/remove/rename/replaceFile/rmdir/removeDir/...`, `File` (move-only handle), USB drive, `changeCount` | `HalStorage` (`lib/hal`: SdFat, the recursive storage lock, TinyUSB drive); `File` = `HalFile`; no internal FS (`mounted(Internal)` is false) |
| `bobo/input.h` (+ portable `input_classify.h`, `input_frame.h`) | keys, touch, power key, USB plug, lid. Event layer: `poll(Event&, waitMs)` (blocking, `Event.tMs`), `post`, per-key `KeyPolicy` (Short on the press edge for keys without a long-press binding), `caps()`, `wakeSources()`. Frame layer (what one loop pass reads): `update/isPressed/wasPressed/wasReleased/getHeldTime/...`, `Device` + `device()`. `BOBO_EVENT_LOOP` (default 0) switches `src/main.cpp` to the event-driven loop | Frame layer = `HalGPIO` (`::gpio`), `Device` = `HalGPIO`, `BTN_*` = its values; event layer Wake-only (input-line level changes) for `BOBO_EVENT_LOOP=1`. SiFli / host: `EventFrame` over a real queue with `EventPump` (KeyClassifier + TouchClassifier) |
| `bobo/kv.h` / `bobo/kv_store.h` | key-value store: NVS-shaped handle functions `kv::open/get_*/set_*/commit/erase_*` and the object form `kv::Store` | `nvs_*` (`Handle` = `nvs_handle_t`, `Err` = `esp_err_t`); `Store` = Arduino `Preferences` |
| `bobo/net.h` | the network service: `Link`, `Lease` (BoBo's Wi-Fi lease: hold / connect / wait, linger, retry backoff, 10-minute pause), `Transfer`, `JobSlot`, `Exclusive`, `request/online/busy/radioGeneration/tick/shutdown/halt/...` | `src/NetworkStartup` itself (`Lease` = `NetworkStartup::WifiLease`, `request()` = `initWifi()`) |
| `bobo/net_wifi.h` | the station and access point for the pages that show or drive Wi-Fi: `connected/status/mode/ssid/rssi/scan*/startAp/...`, the picker's `beginSelection/connect/...` | Arduino `WiFi` (perfect-forwarded members, Arduino types and values) + `NetworkStartup` for the picker |
| `bobo/net_http.h` / `net_download.h` / `net_https.h` | `TlsClient`, `HttpClient`, resumable `fetch()` (+ the security behaviour every backend keeps) / `Downloader` / `https::request/stream/streamBody` | freeink-sdk SecureNet (`SecureClient`, `SecureHttpClient`, `fetchResumable`) / `HttpDownloader` / `mcp::http*` (one header per original header) |
| `bobo/net_ws.h` / `bobo/net_server.h` | `WsClient` (AI voice); `HttpServer`, `WsServer`, `DnsServer` (LAN file transfer) | `voice::WsClient`; Arduino `WebServer` / `DNSServer`, links2004 `WebSocketsServer` |
| `bobo/ota.h` | A/B update: `Update::begin/write/finish/abort`, `status/confirmRunning/rollback/reboot` | ESP-IDF `esp_ota_*` (`Error` = `esp_err_t`, `State` = `esp_ota_img_states_t`); no call site yet |

Rules that keep it free:

- The backend is selected at compile time (`<bobo_backend/...>` comes from the one backend directory on the
  include path). No virtual functions, function-pointer tables or `std::function`.
- ESP32 wrappers are `inline __attribute__((always_inline))` one-liners (`BOBO_INLINE`): a converted call
  compiles to the same instructions as the FreeRTOS / heap_caps call it replaced, including inside IRAM code.
- Types, flags and constants are the native ones (`Ticks` = `TickType_t`, caps = `MALLOC_CAP_*` bits,
  `ms(x)` = `pdMS_TO_TICKS(x)`); `static_assert`s at the end of `esp32/bobo_backend/{mem,os}.h` prove it.
- The library has no firmware source file on purpose: PlatformIO then adds nothing to the link (the 4.7"
  build's layout is pinned separately by scripts/pin_idf_link_order.py; the boot-time swing first blamed on an
  empty .cpp was the unpinned ESP-IDF archive order).
- Host backend for the PC unit tests (`host/`, never built into firmware: `library.json` builds only
  `esp32/`): the functions become plain declarations, `host/bobo_hal_host.cpp` gives weak defaults on the C++
  standard library (kv: an in-memory store), and a test overrides the ones it fakes by defining them. Storage is the exception: the tests fake the card with their own `HalStorage.h` stubs, so `host/bobo_backend/storage.h` forwards every `bobo::storage` call to the stub's `Storage` object (templates, so a stub only needs the members its code calls). Build a test with
  `-I lib/bobo-hal/include -I lib/bobo-hal/host [lib/bobo-hal/host/bobo_hal_host.cpp]`; self-test in
  `test/bobo_hal_host/`. Net follows the storage rule: with a `<NetworkStartup.h>` on the test's include path
  (the real one or a stand-in) every `bobo::net` name forwards to it; without one, `host/bobo_hal_host_net.cpp`
  has weak defaults. `test/bobo_net_host/run.sh` runs the real `NetworkStartup.cpp`, SecureNet's HTTP client
  and the OTA model through these names.
- Wrappers never allocate, copy or lock on their own. Take the address of a wrapper only if an out-of-line
  copy is acceptable (pass `heap_caps_free` itself where a deleter function pointer is needed).
