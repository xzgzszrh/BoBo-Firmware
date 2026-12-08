#include "Cellular.h"

#include <GfxRenderer.h>
#include <Logging.h>

#include "CrossPointSettings.h"

#if FREEINK_DEVICE_METALIO_EINK4
#include <driver/gpio.h>
#include <esp_app_desc.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_netif.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <uart_eth_modem/uart_eth_modem.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>
#endif

namespace cellular {
namespace {

// "4" and "G" of the glyph, 5 x 7 px, one row per byte (bit 4 = left column).
constexpr uint8_t kFour[7] = {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010};
constexpr uint8_t kG[7] = {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01110};

void drawChar(const GfxRenderer& renderer, const uint8_t (&rows)[7], const int x, const int y, const int s,
              const bool black) {
  for (int row = 0; row < 7; ++row)
    for (int col = 0; col < 5; ++col)
      if ((rows[row] >> (4 - col)) & 1) renderer.fillRect(x + col * s, y + row * s, s, s, black);
}

#if FREEINK_DEVICE_METALIO_EINK4
// Vendor board config (reference/Metalio-E-INK4 main/boards/metalio-e-ink-4/config.h).
constexpr gpio_num_t kTxPin = GPIO_NUM_12;
constexpr gpio_num_t kRxPin = GPIO_NUM_11;
constexpr gpio_num_t kMrdyPin = GPIO_NUM_21;
constexpr gpio_num_t kSrdyPin = GPIO_NUM_5;
constexpr int kBaud = 2000000;
// The module cold-starts when MAIN_PWR comes up: the first AT a second later (the vendor's
// kMainRailCellularSettleMs), then four at 500 ms (UartEthModem::AtDetect).
constexpr uint32_t kSettleMs = 1000;
// The probe: the settle, then AT at 2 and 3 Mbaud, takes under 8 s.
constexpr uint32_t kProbeWaitMs = 15000;
constexpr char kNvs[] = "cell";

enum : uint8_t { kUnknown, kAbsent, kPresent };
std::atomic<uint8_t> presence{kUnknown};
std::atomic<State> state{State::Off};
std::atomic<int> signal{99};  // AT+CSQ rssi
std::atomic<bool> linkUp{false};
std::atomic<bool> probing{false};
std::atomic<bool> probeTried{false};  // this boot, or since the rail came back
std::atomic<bool> probeAborted{false};
std::atomic<int8_t> probeResult{-1};  // the probe's answer: -1 none, 0 silent, 1 answered
std::atomic<bool> railDown{false};
std::atomic<int8_t> simSlot{-1};     // the slot the link reported (UartEthModem::kSimTray, kSimBuiltIn)
std::atomic<bool> trayEmpty{false};  // auto found no card in the tray this boot: the built-in card
std::atomic<bool> autoSim{false};    // the running link picks its slot itself (kSimAuto)
std::atomic<bool> retrying{false};   // retryTask is restarting the link
std::atomic<bool> retryAgain{false};  // retry() was called again meanwhile

// The driver object (the probe's or the link's): created, started and stopped under the lock.
std::mutex lifecycle;
UartEthModem* modem = nullptr;
bool resume = false;    // the link ran when the rail went down
bool wantLink = false;  // asked for before the probe answered

const char* name(const State s) {
  switch (s) {
    case State::Off:
      return "off";
    case State::Starting:
      return "starting";
    case State::Registering:
      return "registering";
    case State::Online:
      return "online";
    case State::NoSim:
      return "no SIM";
    case State::NoService:
      return "no service";
    case State::NoModule:
      return "no module";
    case State::Failed:
      return "failed";
  }
  return "?";
}

// The answer belongs to this firmware build: the first boot of a new build asks again.
const char* buildId() {
  static char id[9] = {};
  if (!id[0]) esp_app_get_elf_sha256(id, sizeof(id));
  return id;
}

uint8_t loadPresence() {
  nvs_handle_t nvs;
  if (nvs_open(kNvs, NVS_READONLY, &nvs) != ESP_OK) return kUnknown;
  char build[12] = {};
  size_t length = sizeof(build);
  uint8_t found = 0;
  const bool stored =
      nvs_get_str(nvs, "build", build, &length) == ESP_OK && nvs_get_u8(nvs, "present", &found) == ESP_OK;
  nvs_close(nvs);
  if (!stored || strcmp(build, buildId()) != 0) return kUnknown;
  return found ? kPresent : kAbsent;
}

void savePresence(const bool found) {
  nvs_handle_t nvs;
  if (nvs_open(kNvs, NVS_READWRITE, &nvs) != ESP_OK) return;
  nvs_set_str(nvs, "build", buildId());
  nvs_set_u8(nvs, "present", found ? 1 : 0);
  nvs_commit(nvs);
  nvs_close(nvs);
}

// From the driver's init task. ctx: the probe's answer, or nullptr for the link.
void onReport(const UartEthModem::Report report, const int value, void* ctx) {
  using Report = UartEthModem::Report;
  if (ctx) {
    if (report == Report::Detected || report == Report::NotDetected)
      static_cast<std::atomic<int8_t>*>(ctx)->store(report == Report::Detected ? 1 : 0);
    return;
  }
  State next;
  switch (report) {
    case Report::Signal:
      signal.store(value);
      return;
    case Report::SimSlot:
      simSlot.store(static_cast<int8_t>(value));
      if (autoSim.load() && value == UartEthModem::kSimBuiltIn) trayEmpty.store(true);
      LOG_INF("CELL", "SIM: %s%s", value == UartEthModem::kSimTray ? "card tray" : "built-in card",
              autoSim.load() ? " (auto)" : "");
      return;
    case Report::Detected:
      return;
    case Report::NotDetected:
      next = State::NoModule;
      break;
    case Report::NoSim:
      next = State::NoSim;
      break;
    case Report::Registering:
      next = State::Registering;
      break;
    case Report::NoService:
      next = State::NoService;
      break;
    case Report::Online:
      next = State::Online;
      break;
    default:
      next = State::Failed;
      break;
  }
  state.store(next);
  LOG_INF("CELL", "link: %s", name(next));
}

// What Arduino's Wi-Fi start sets up too; Wi-Fi may not have run this boot.
bool systemReady() {
  static bool ready = false;
  if (ready) return true;
  esp_err_t err = esp_netif_init();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    LOG_ERR("CELL", "esp_netif_init: %d", static_cast<int>(err));
    return false;
  }
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    LOG_ERR("CELL", "event loop: %d", static_cast<int>(err));
    return false;
  }
  // No ESP_INTR_FLAG_IRAM (vendor): the SRDY ISR is masked while the flash cache is off.
  err = gpio_install_isr_service(0);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    LOG_ERR("CELL", "GPIO ISR service: %d", static_cast<int>(err));
    return false;
  }
  ready = true;
  return true;
}

// The link's SIM slot from the setting; auto skips a tray it found empty this boot.
int simConfig() {
  switch (SETTINGS.cellSimSlot) {
    case CrossPointSettings::CELL_SIM_TRAY:
      return UartEthModem::kSimTray;
    case CrossPointSettings::CELL_SIM_BUILTIN:
      return UartEthModem::kSimBuiltIn;
    default:
      return trayEmpty.load() ? UartEthModem::kSimBuiltIn : UartEthModem::kSimAuto;
  }
}

// Under the lock. In internal RAM, as the vendor keeps it: the UHCI and SRDY interrupts read it.
bool create(void* ctx) {
  if (!systemReady()) return false;
  void* memory = heap_caps_malloc(sizeof(UartEthModem), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!memory) return false;
  UartEthModem::Config config;
  config.uart_num = UART_NUM_1;
  config.baud_rate = kBaud;
  config.tx_pin = kTxPin;
  config.rx_pin = kRxPin;
  config.mrdy_pin = kMrdyPin;
  config.srdy_pin = kSrdyPin;
  if (!ctx) {  // the link (the probe only asks for AT)
    config.sim_slot = simConfig();
    autoSim = config.sim_slot == UartEthModem::kSimAuto;
  }
  modem = new (memory) UartEthModem(config, &onReport, ctx);
  return true;
}

// Under the lock; the driver is stopped.
void destroy() {
  if (!modem) return;
  modem->~UartEthModem();
  heap_caps_free(modem);
  modem = nullptr;
}

bool startLocked(const uint32_t settleMs) {
  state = State::Starting;
  signal = 99;
  if (!create(nullptr) || modem->Start(UartEthModem::Mode::kLink, settleMs) != ESP_OK) {
    destroy();
    state = State::Off;
    LOG_ERR("CELL", "link: no start (internal RAM %u)",
            static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
    return false;
  }
  linkUp = true;
  LOG_INF("CELL", "link: starting");
  return true;
}

void stopLocked() {
  modem->Shutdown();
  destroy();
  linkUp = false;
  state = State::Off;
  signal = 99;
  LOG_INF("CELL", "link: stopped");
}

// retry()'s restart, on its own task: the AT+CFUN=0 before the stop alone can take its full 3 s
// while the module is registering, which held the UI that long. Settings that changed meanwhile
// (another SIM slot) take one more round.
void retryTask(void*) {
  do {
    std::lock_guard<std::mutex> lock(lifecycle);
    if (linkUp.load()) {
      stopLocked();
      if (!railDown.load() && selected()) startLocked(0);
    }
  } while (retryAgain.exchange(false));
  retrying = false;
  vTaskDelete(nullptr);
}

// One AT probe: the driver in probe mode, then the answer to NVS (this task's stack is internal
// RAM). A rail cut meanwhile keeps no answer.
void probeTask(void*) {
  bool started = false;
  {
    std::lock_guard<std::mutex> lock(lifecycle);
    if (!modem && !railDown.load() && create(&probeResult)) {
      started = modem->Start(UartEthModem::Mode::kProbe, kSettleMs) == ESP_OK;
      if (!started) destroy();
    }
  }
  for (uint32_t waited = 0; started && waited < kProbeWaitMs && probeResult.load() < 0 && !probeAborted.load();
       waited += 100)
    vTaskDelay(pdMS_TO_TICKS(100));
  int8_t found = -1;
  bool link = false;
  {
    std::lock_guard<std::mutex> lock(lifecycle);
    if (started) {
      modem->Stop();
      destroy();
    }
    if (!probeAborted.load()) found = probeResult.load();
    if (found >= 0) presence = found ? kPresent : kAbsent;
    if (found == 1) link = std::exchange(wantLink, false);
  }
  if (found >= 0) savePresence(found == 1);
  LOG_INF("CELL", "probe: %s", found == 1 ? "module present" : found == 0 ? "no module" : "no answer kept");
  probing = false;
  if (link && selected()) start();
  vTaskDelete(nullptr);
}
#endif

}  // namespace

#if FREEINK_DEVICE_METALIO_EINK4

bool present() { return presence.load() == kPresent; }

bool known() { return presence.load() != kUnknown; }

void probeOnce() {
  static bool loaded = false;
  if (!loaded) {
    loaded = true;
    presence = loadPresence();
    LOG_INF("CELL", "module: %s",
            presence.load() == kPresent ? "present" : presence.load() == kAbsent ? "absent" : "not asked by this build");
    bool link = false;
    if (presence.load() == kPresent) {
      std::lock_guard<std::mutex> lock(lifecycle);
      link = std::exchange(wantLink, false);
    }
    if (link && selected()) start();
  }
  if (presence.load() != kUnknown || probing.load() || railDown.load() || probeTried.exchange(true)) return;
  probeAborted = false;
  probeResult = -1;
  probing = true;
  if (xTaskCreate(&probeTask, "cell_probe", 4096, nullptr, 3, nullptr) != pdPASS) {
    probing = false;
    LOG_ERR("CELL", "probe: no task (out of memory)");
  }
}

void probe() {
  probeTried = false;
  probeOnce();
}

bool selected() {
  return SETTINGS.netTransport == 1 && SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE &&
         presence.load() != kAbsent;
}

Status status() {
  Status s;
  s.state = state.load();
  s.probing = probing.load();
  const int v = signal.load();
  if (s.state == State::Online && v >= 0 && v != 99) s.bars = v <= 9 ? 1 : v <= 14 ? 2 : v <= 19 ? 3 : 4;
  return s;
}

bool start() {
  std::lock_guard<std::mutex> lock(lifecycle);
  if (linkUp.load()) return true;
  if (railDown.load() || presence.load() == kAbsent) return false;
  if (presence.load() == kUnknown || modem) {
    // The probe answers first (probeOnce() runs it); the link follows if the module answered.
    wantLink = true;
    return true;
  }
  return startLocked(0);
}

void stop() {
  std::lock_guard<std::mutex> lock(lifecycle);
  wantLink = false;
  if (linkUp.load()) stopLocked();
}

bool running() { return linkUp.load(); }

bool online() { return state.load() == State::Online; }

Sim activeSim() {
  const int8_t slot = simSlot.load();
  if (slot == UartEthModem::kSimTray) return Sim::Tray;
  return slot == UartEthModem::kSimBuiltIn ? Sim::BuiltIn : Sim::Unknown;
}

void retry() {
  trayEmpty = false;
  if (!linkUp.load()) return;
  if (retrying.exchange(true)) {
    retryAgain = true;
    return;
  }
  state = State::Starting;  // shown at once; the restart runs on retryTask
  if (xTaskCreate(&retryTask, "cell_retry", 4096, nullptr, 3, nullptr) != pdPASS) {
    retrying = false;
    LOG_ERR("CELL", "retry: no task (out of memory)");
  }
}

NetworkStartup::ConnectResult request() {
  using Result = NetworkStartup::ConnectResult;
  switch (state.load()) {
    case State::Online:
      return Result::Connected;
    case State::Starting:
    case State::Registering:
      return Result::Connecting;
    case State::Off:
      return start() ? Result::Connecting : Result::Unavailable;
    default:  // no SIM, no service, no module, failed: until the user switches away and back
      return Result::Unavailable;
  }
}

void railOff() {
  std::lock_guard<std::mutex> lock(lifecycle);
  railDown = true;
  if (linkUp.load()) {
    resume = true;
    stopLocked();
  } else if (modem) {
    // The probe's: its task frees it and keeps no answer
    probeAborted = true;
    modem->Stop();
  }
}

void railOn() {
  std::lock_guard<std::mutex> lock(lifecycle);
  railDown = false;
  probeTried = false;  // a probe the cut interrupted runs again
  if (std::exchange(resume, false) && !modem && selected()) startLocked(kSettleMs);
}

void logStatus() {
  const Status s = status();
  const uint8_t p = presence.load();
  LOG_INF("CELL", "module=%s transport=%u selected=%u link=%s up=%u csq=%d bars=%u probing=%u sim=%d/%u tray_empty=%u",
          p == kPresent ? "present" : p == kAbsent ? "absent" : "unknown", static_cast<unsigned>(SETTINGS.netTransport),
          selected() ? 1U : 0U, name(s.state), linkUp.load() ? 1U : 0U, signal.load(), static_cast<unsigned>(s.bars),
          s.probing ? 1U : 0U, static_cast<int>(simSlot.load()), static_cast<unsigned>(SETTINGS.cellSimSlot),
          trayEmpty.load() ? 1U : 0U);
}

std::string debugAt(const char* command) {
  std::lock_guard<std::mutex> lock(lifecycle);
  if (!modem || !linkUp.load()) return "ERR no link (pick 4G first)";
  std::string resp;
  const esp_err_t err = modem->SendAt(command, resp, 5000);
  for (char& c : resp)
    if (c == '\r' || c == '\n') c = ' ';
  return err == ESP_OK ? resp : std::string("ERR ") + esp_err_to_name(err) + " " + resp;
}

#else  // no 4G module on this board

bool present() { return false; }
bool known() { return true; }
void probeOnce() {}
void probe() {}
bool selected() { return false; }
Status status() { return {}; }
bool start() { return false; }
void stop() {}
bool running() { return false; }
bool online() { return false; }
Sim activeSim() { return Sim::Unknown; }
void retry() {}
NetworkStartup::ConnectResult request() { return NetworkStartup::ConnectResult::Unavailable; }
void railOff() {}
void railOn() {}
void logStatus() {}
std::string debugAt(const char*) { return "ERR no 4G module on this board"; }

#endif

void drawGlyph(const GfxRenderer& renderer, const int x, const int y, const int scale, const bool black) {
  const int s = scale < 1 ? 1 : scale;
  const int bars = status().bars;
  const int bottom = y + kGlyphH * s;
  // Bars 2 px wide, 1 px apart, 4 to 13 px tall; an empty one is a 1 px stub.
  for (int i = 0; i < 4; ++i) {
    const int top = i < bars ? bottom - (4 + 3 * i) * s : bottom - s;
    renderer.fillRect(x + 3 * i * s, top, 2 * s, bottom - top, black);
  }
  drawChar(renderer, kFour, x + 13 * s, y + 6 * s, s, black);
  drawChar(renderer, kG, x + 19 * s, y + 6 * s, s, black);
}

}  // namespace cellular
