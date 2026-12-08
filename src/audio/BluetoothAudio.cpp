#include "BluetoothAudio.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <HardwareSerial.h>
#include <I18n.h>
#include <Logging.h>
#include <PersistableStore.h>
#include <SdPaths.h>
#include <Utf8.h>
#include <driver/pulse_cnt.h>
#include <bobo/os.h>

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CrossPointSettings.h"
#include "activities/Activity.h"  // ActivityManager needs Activity complete
#include "activities/RenderLock.h"
#include "ai/PsramTask.h"
#include "ai/VoiceAudio.h"
#include "components/UITheme.h"
#include "network/Cellular.h"
#include <bobo/time.h>
#if FREEINK_DEVICE_METALIO_EINK4
#include <MetalioEInk4Board.h>
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
#include <MetalioPlusBoard.h>
#endif

namespace bt {
namespace {

// Vendor board configs (reference/Metalio-E-INK4*/main/boards/*/config.h).
#if FREEINK_DEVICE_METALIO_EINK4
constexpr bool kSupported = true;
constexpr int kUartRx = 47, kUartTx = 48;
#elif FREEINK_DEVICE_METALIO_EINK4PLUS
constexpr bool kSupported = true;
constexpr int kUartRx = MPLUS_BT_UART_RX_GPIO, kUartTx = MPLUS_BT_UART_TX_GPIO;
#else
constexpr bool kSupported = false;
constexpr int kUartRx = -1, kUartTx = -1;
#endif

constexpr uint32_t kModeSettleMs = 700;     // AT+RX/AT+TX to AT+MODE (vendor mode_cmd_task)
constexpr uint32_t kModeAckMs = 1000;       // "SET MODE n" after AT+MODE
constexpr uint32_t kConnectTimeoutMs = 25000;
constexpr uint32_t kScanTimeoutMs = 30000;  // the module ends an inquiry itself after ~10 s
constexpr uint32_t kScoTimeoutMs = 3000;
constexpr uint32_t kToastMs = 2500;
constexpr uint32_t kBootReconnectDelayMs = 4000;
// The I2S frame rate in mode 1 (vendor README: "I2S 全双工 @ 16 kHz").
constexpr uint32_t kLocalRate = voice::VoiceAudio::kSampleRate;

// The remembered headsets, most recent first, and whether the last one was
// still connected when the device last went to sleep (the boot reconnect).
// Like the Wi-Fi credentials, kept out of settings.json: 恢复默认设置 keeps them.
class BtStore : public PersistableStore<BtStore> {
  BtStore() = default;
  friend class PersistableStore<BtStore>;

 public:
  Device headsets[kMaxRemembered];
  int count = 0;
  bool resume = false;

  static const char* getFilePath() { return sdpaths::kBluetoothFile; }
  void toJson(JsonDocument& doc) const {
    JsonArray list = doc["headsets"].to<JsonArray>();
    for (int i = 0; i < count; ++i) {
      JsonObject o = list.add<JsonObject>();
      o["addr"] = headsets[i].addr;
      o["name"] = headsets[i].name;
    }
    doc["resume"] = resume;
  }
  bool fromJson(JsonVariantConst doc) {
    count = 0;
    for (JsonVariantConst o : doc["headsets"].as<JsonArrayConst>()) {
      if (count >= kMaxRemembered) break;
      const char* addr = o["addr"] | "";
      if (strlen(addr) != kAddrLen) continue;
      snprintf(headsets[count].addr, sizeof(headsets[count].addr), "%s", addr);
      utf8CopyTruncated(headsets[count].name, sizeof(headsets[count].name), o["name"] | "");
      ++count;
    }
    resume = doc["resume"] | false;
    return true;
  }
};

BtStore& store() { return BtStore::getInstance(); }

enum class OpKind : uint8_t { Connect, Disconnect, Scan, StopScan, Speaker, ExitSpeaker, PlayPause, Mode, Raw };

struct Op {
  OpKind kind;
  Device device;
  char raw[64];
};

HardwareSerial uart(2);
bobo::os::MutexHandle lock_ = nullptr;    // the strings and lists below
bobo::os::MutexHandle opLock_ = nullptr;  // one AT sequence at a time
bobo::os::MutexHandle txLock_ = nullptr;  // whole AT lines on the UART
bobo::os::QueueHandle ops_ = nullptr;
voice::PsramTask task_{4096};
bobo::os::TaskHandle taskHandle_ = nullptr;
std::atomic<bool> started_{false};

std::atomic<Mode> mode_{Mode::Unknown};
std::atomic<Link> link_{Link::Idle};
std::atomic<uint32_t> rev_{0};
std::atomic<bool> sco_{false};
std::atomic<bool> hfp_{false};  // the headset's hands-free link is up (SCO possible)
std::atomic<bool> streaming_{false};  // A2DP to the headset (toggled by AT+PP)
std::atomic<bool> phone_{false};      // mode 3: a phone is connected
std::atomic<bool> scanning_{false};
std::atomic<bool> inquiring_{false};  // the module said INQUIRING START, not yet INQ COMPLETE
// Mode switches in a row the module did not answer at all (it hangs at times:
// then only a power cycle brings it back, see powerCycleLocked()).
int silentSwitches_ = 0;
uint32_t lastPowerCycleAt_ = 0;
std::atomic<uint32_t> deadline_{0};   // of the scan or connect in progress
std::atomic<bool> userConnect_{false};
// A chat left the headset for the device speaker; endSession() reconnects.
std::atomic<bool> restoreAfter_{false};
std::atomic<uint32_t> preparedAt_{0};  // AT+RX=2 sent by prepareSession() (0 = not)
std::atomic<uint32_t> headsetRate_{0};  // measured at the last headset session
std::atomic<uint32_t> echoUntil_{0};    // BT:AT prints the replies until then
std::atomic<uint32_t> lastLineAt_{0};
std::atomic<uint32_t> rxBytes_{0};  // diagnostics (BT:STATE)

Device current_;  // being connected / connected (lock_)
char nameOut_[kNameLen + 1] = {};
char speakerName_[kNameLen + 1] = {};
Device found_[kMaxFound];
int foundCount_ = 0;

// Main-loop work posted by the service task (lock_).
bool rememberPending_ = false;
Device rememberDevice_;
std::atomic<int8_t> resumePending_{-1};  // -1 none, else the new BtStore::resume
std::atomic<StrId> toast_{StrId::STR_NONE_OPT};
std::atomic<bool> linkChanged_{false};

struct Guard {
  explicit Guard(bobo::os::MutexHandle s) : s_(s) { bobo::os::mutex_lock(s_); }
  ~Guard() { bobo::os::mutex_unlock(s_); }
  bobo::os::MutexHandle s_;
};

void bump() { rev_.fetch_add(1); }

void setToast(const StrId id) { toast_.store(id); }

bool isHex(const char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

bool onTask() { return taskHandle_ && bobo::os::current_task() == taskHandle_; }

void pumpUart();

// Waits ms; the service task keeps reading the module meanwhile.
void waitMs(const uint32_t ms) {
  if (!onTask()) {
    bobo::os::sleep_ms(ms);
    return;
  }
  const uint32_t start = bobo::time::millis();
  while (bobo::time::millis() - start < ms) {
    pumpUart();
    bobo::os::sleep_ms(10);
  }
}

template <typename Pred>
bool waitUntil(Pred pred, const uint32_t ms) {
  const uint32_t start = bobo::time::millis();
  while (!pred()) {
    if (bobo::time::millis() - start >= ms) return false;
    waitMs(10);
  }
  return true;
}

void setLink(const Link link) {
  if (link_.exchange(link) != link) {
    linkChanged_ = true;
    bump();
  }
}

void clearCurrent() {
  Guard g(lock_);
  current_ = Device{};
}

void addFound(const char* addr, const char* name) {
  Guard g(lock_);
  for (int i = 0; i < foundCount_; ++i) {
    if (!strcmp(found_[i].addr, addr)) {
      if (name[0]) utf8CopyTruncated(found_[i].name, sizeof(found_[i].name), name);
      return;
    }
  }
  if (foundCount_ >= kMaxFound) return;
  snprintf(found_[foundCount_].addr, sizeof(found_[foundCount_].addr), "%s", addr);
  utf8CopyTruncated(found_[foundCount_].name, sizeof(found_[foundCount_].name), name);
  ++foundCount_;
}

// The headset the module connected on its own (RECONNECT): the last one.
void presumeLastHeadset() {
  Guard g(lock_);
  if (current_.addr[0] || store().count == 0) return;
  current_ = store().headsets[0];
}

void onConnected() {
  if (mode_.load() == Mode::Speaker) {
    phone_ = true;
    bump();
    return;
  }
  presumeLastHeadset();
  {
    Guard g(lock_);
    if (current_.addr[0]) {
      rememberDevice_ = current_;
      rememberPending_ = true;
    }
    snprintf(nameOut_, sizeof(nameOut_), "%s", current_.name[0] ? current_.name : current_.addr);
  }
  streaming_ = false;
  sco_ = false;
  resumePending_ = 1;
  deadline_ = 0;
  if (userConnect_.exchange(false)) setToast(StrId::STR_BT_TOAST_CONNECTED);
  setLink(Link::Connected);
}

void onDisconnected() {
  if (mode_.load() == Mode::Speaker) {
    phone_ = false;
    bump();
    return;
  }
  if (link_.load() == Link::Idle) return;
  sco_ = false;
  hfp_ = false;
  streaming_ = false;
  clearCurrent();
  setLink(Link::Idle);
}

// One report: vendor bluetooth_screen.cc handle_response_line, plus what
// this module was seen to send (SLC CONNECT SUCCESS/TIMEOUT for the hands-free
// profile, REMOTE DISCON, RECONNECT DEVICE NAME:<name>).
void handleSegment(char* line) {
  size_t n = strlen(line);
  while (n && (line[n - 1] == ' ' || line[n - 1] == '\r')) line[--n] = 0;
  while (*line == ' ') ++line;
  if (!*line) return;
  lastLineAt_ = bobo::time::millis();
  LOG_INF("BT", "rx: %s", line);
  if (bobo::time::millis() < echoUntil_.load()) logSerial.printf("BT_RX:%s\n", line);

  if (!strncmp(line, "SET MODE ", 9) && line[9] >= '1' && line[9] <= '3') {
    mode_ = static_cast<Mode>(line[9] - '0');
    bump();
    return;
  }
  if (strstr(line, "INQUIRING START")) {
    scanning_ = true;
    inquiring_ = true;
    bump();
    return;
  }
  if (!strncmp(line, "AT+BT:", 6)) {
    const char* payload = line + 6;
    if (strlen(payload) < kAddrLen) return;
    for (size_t i = 0; i < kAddrLen; ++i)
      if (!isHex(payload[i])) return;
    char addr[kAddrLen + 1];
    memcpy(addr, payload, kAddrLen);
    addr[kAddrLen] = 0;
    const char* name = payload + kAddrLen;
    while (*name == ' ') ++name;
    addFound(addr, name);
    bump();
    return;
  }
  if (strstr(line, "INQ COMPLETE")) {
    scanning_ = false;
    inquiring_ = false;
    if (link_.load() == Link::Scanning) setLink(Link::Idle);
    bump();
    return;
  }
  if (strstr(line, "SETUP SCO")) {
    sco_ = true;
    bump();
    return;
  }
  if (strstr(line, "DISC SCO")) {
    sco_ = false;
    bump();
    return;
  }
  // The hands-free link (mic) comes up, or not, after the music link.
  if (strstr(line, "SLC CONNECT")) {
    hfp_ = strstr(line, "SUCCESS") != nullptr;
    bump();
    return;
  }
  if (strstr(line, "REMOTE DISCON")) {
    onDisconnected();
    return;
  }
  if (strstr(line, "CONNECT SUCCESS")) {
    onConnected();
    return;
  }
  if (strstr(line, "CONNECT TIMEOUT") || strstr(line, "CONNECT FAIL")) {
    if (link_.load() == Link::Connecting) {
      clearCurrent();
      deadline_ = 0;
      if (userConnect_.exchange(false)) setToast(StrId::STR_BT_TOAST_CONNECT_FAILED);
      setLink(Link::Idle);
    }
    return;
  }
  if (strstr(line, "DISCONNECT") || strstr(line, "LINK LOSS") || strstr(line, "LINKLOSS")) {
    onDisconnected();
    return;
  }
  if (const char* re = strstr(line, "RECONNECT")) {
    // Entering mode 2 the module pages the last headset on its own.
    if (mode_.load() != Mode::Speaker && link_.load() != Link::Connected) {
      mode_ = Mode::Headset;
      presumeLastHeadset();
      if (const char* name = strstr(re, "NAME:")) {
        Guard g(lock_);
        if (!current_.name[0]) utf8CopyTruncated(current_.name, sizeof(current_.name), name + 5);
      }
      deadline_ = bobo::time::millis() + kConnectTimeoutMs;
      setLink(Link::Connecting);
    }
    return;
  }
  if (strstr(line, "CONNECTING")) {
    if (mode_.load() == Mode::Headset && link_.load() != Link::Connected) {
      // The module paging on its own (a remembered headset out of range) gets the same timeout as
      // every other connect: set once, so a report repeated while it pages does not extend it, and
      // service() stops holding the auto-sleep when it expires (it held it for good before).
      uint32_t none = 0;
      deadline_.compare_exchange_strong(none, bobo::time::millis() + kConnectTimeoutMs);
      setLink(Link::Connecting);
    }
    return;
  }
}

// Where a report starts inside `s` (after its first character), or nullptr.
// The module ends most replies with no line break, so reports that arrive
// together run into each other ("SET MODE 2RECONNECT DEVICE NAME:...").
char* nextReport(char* s) {
  static constexpr const char* kStarts[] = {"AT+",      "SET MODE",  "INQUIRING", "INQ COMPLETE", "RECONNECT",
                                            "SLC CONNECT", "REMOTE DISCON", "SETUP SCO", "DISC SCO",     "CONNECT"};
  for (char* p = s + 1; *p; ++p) {
    for (const char* start : kStarts) {
      if (strncmp(p, start, strlen(start)) != 0) continue;
      // CONNECT inside RECONNECT / SLC CONNECT / DISCONNECT is not a new report.
      if (!strcmp(start, "CONNECT") && ((p - s >= 2 && !strncmp(p - 2, "RE", 2)) ||
                                         (p - s >= 4 && !strncmp(p - 4, "SLC ", 4)) ||
                                         (p - s >= 3 && !strncmp(p - 3, "DIS", 3))))
        continue;
      return p;
    }
  }
  return nullptr;
}

void handleLine(char* line) {
  while (line && *line) {
    char* next = nextReport(line);
    char saved = 0;
    if (next) {
      saved = *next;
      *next = 0;
    }
    handleSegment(line);
    if (!next) break;
    *next = saved;
    line = next;
  }
}

void pumpUart() {
  static char line[192];
  static size_t len = 0;
  static uint32_t lastByteAt = 0;
  if (!started_) return;
  for (int i = 0; i < 512 && uart.available() > 0; ++i) {
    const int c = uart.read();
    if (c < 0) break;
    lastByteAt = bobo::time::millis();
    rxBytes_.fetch_add(1);
    if (c == '\n' || c == '\r') {
      if (len) {
        line[len] = 0;
        handleLine(line);
        len = 0;
      }
    } else if (len < sizeof(line) - 1) {
      line[len++] = c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
    }
  }
  // Some replies come without a line end: a pause ends them too.
  if (len && bobo::time::millis() - lastByteAt > 60) {
    line[len] = 0;
    handleLine(line);
    len = 0;
  }
}

void rawSend(const char* cmd) {
  if (!started_) return;
  Guard g(txLock_);
  LOG_INF("BT", "tx: %s", cmd);
  uart.print(cmd);
  uart.print("\r\n");
  uart.flush();
}

void switchModeLocked(Mode target, uint32_t sentFirstAt = 0);

// MAIN_PWR (TCA9555 P0.6) feeds the Bluetooth audio module (and the 4G modem
// on boards with one; vendor power_hw.cc); the vibration motor needs it too
// (pass-3 test: haptics died when it was cut). Cycling it cold-starts the
// module, which wants ~0.4 s before AT. Used when it stopped answering.
bool powerCycleLocked() {
#if FREEINK_DEVICE_METALIO_EINK4
  LOG_INF("BT", "module not answering: power cycle");
  lastPowerCycleAt_ = bobo::time::millis();
  cellular::railOff();  // the 4G modem on the same rail: AT+CFUN=0 before the cut
  if (!freeink::metalio::setOutput(freeink::metalio::PIN_MAIN_POWER, false)) {
    cellular::railOn();
    return false;
  }
  waitMs(300);
  if (!freeink::metalio::setOutput(freeink::metalio::PIN_MAIN_POWER, true)) return false;
  waitMs(600);
  cellular::railOn();  // a link that ran starts again (its first AT 1 s later)
  mode_ = Mode::Unknown;
  sco_ = hfp_ = streaming_ = phone_ = scanning_ = inquiring_ = false;
  clearCurrent();
  setLink(Link::Idle);
  bump();
  return true;
#else
  return false;
#endif
}

// Lets the module finish what it is doing before a mode switch: an inquiry
// (up to ~12 s) and a burst of reports (it drops commands while paging).
void settleLocked() {
  if (inquiring_.load()) waitUntil([] { return !inquiring_.load(); }, 12000);
  inquiring_ = false;
  waitUntil([] { return bobo::time::millis() - lastLineAt_.load() > 400; }, 2000);
}

// The vendor's mode sequences (mode_cmd_task): the first line, ~0.7 s, then
// AT+MODE. sentFirstAt: when prepareSession() already sent the first line.
void switchModeLocked(const Mode target, const uint32_t sentFirstAt) {
  const char* first = target == Mode::Local ? "AT+RX=2" : target == Mode::Headset ? "AT+TX=1" : "AT+RX=1";
  if (!sentFirstAt) settleLocked();
  const uint32_t heardBefore = rxBytes_.load();
  if (!sentFirstAt && target == Mode::Headset) {
    // AT+TX=1 while the transmitter is already on (the module answers with the
    // previous value, "AT+TX=1") leaves mode 2 deaf to AT+INQUIRING: turn it
    // off first so it starts afresh.
    rawSend("AT+TX=0");
    waitMs(300);
  }
  if (!sentFirstAt) rawSend(first);
  const uint32_t since = sentFirstAt ? bobo::time::millis() - sentFirstAt : 0;
  if (since < kModeSettleMs) waitMs(kModeSettleMs - since);
  char cmd[16];
  snprintf(cmd, sizeof(cmd), "AT+MODE=%d", static_cast<int>(target));
  mode_ = Mode::Unknown;
  rawSend(cmd);
  if (!waitUntil([target] { return mode_.load() == target; }, kModeAckMs)) {
    LOG_INF("BT", "no SET MODE %d reply", static_cast<int>(target));
    mode_ = target;
    // Not a byte back for two switches running: the module hung. Once a minute
    // at most, power-cycle it and switch again.
    if (rxBytes_.load() == heardBefore && ++silentSwitches_ >= 2 &&
        (!lastPowerCycleAt_ || bobo::time::millis() - lastPowerCycleAt_ > 60000) && powerCycleLocked()) {
      silentSwitches_ = 0;
      switchModeLocked(target);
      return;
    }
  } else {
    silentSwitches_ = 0;
  }
  if (target != Mode::Headset) {
    sco_ = false;
    hfp_ = false;
    streaming_ = false;
    scanning_ = false;
    if (link_.load() != Link::Idle) {
      clearCurrent();
      setLink(Link::Idle);
    }
  }
  if (target != Mode::Speaker) phone_ = false;
  bump();
}

bool currentIs(const char* addr) {
  Guard g(lock_);
  return !strcmp(current_.addr, addr);
}

bool lastIs(const char* addr) {
  Guard g(lock_);
  return store().count > 0 && !strcmp(store().headsets[0].addr, addr);
}

void ensureMode(const Mode target) {
  if (mode_.load() != target) switchModeLocked(target);
}

// Runs with opLock_ held.
void runOp(const Op& op) {
  switch (op.kind) {
    case OpKind::Connect: {
      {
        Guard l(lock_);
        current_ = op.device;
      }
      if (mode_.load() != Mode::Headset) {
        switchModeLocked(Mode::Headset);
        // Entering mode 2 the module reconnects the last headset by itself.
        if (lastIs(op.device.addr)) waitUntil([] { return link_.load() == Link::Connected; }, 2500);
      }
      scanning_ = false;
      if (link_.load() == Link::Connected && currentIs(op.device.addr)) break;
      {
        Guard l(lock_);
        current_ = op.device;
      }
      char cmd[32];
      snprintf(cmd, sizeof(cmd), "AT+CONNECT=%s", op.device.addr);
      deadline_ = bobo::time::millis() + kConnectTimeoutMs;
      setLink(Link::Connecting);
      rawSend(cmd);
      break;
    }
    case OpKind::Disconnect:
      // The module has no disconnect command: leaving mode 2 drops the link.
      userConnect_ = false;
      resumePending_ = 0;
      restoreAfter_ = false;
      switchModeLocked(Mode::Local);
      break;
    case OpKind::Scan:
      if (mode_.load() != Mode::Headset) {
        switchModeLocked(Mode::Headset);
        // Entering mode 2 the module may page the last headset first; an
        // inquiry sent meanwhile is ignored. Wait for that to settle.
        waitMs(1500);
        waitUntil([] { return bobo::time::millis() - lastLineAt_.load() > 800; }, 6000);
      }
      {
        Guard l(lock_);
        foundCount_ = 0;
      }
      scanning_ = true;
      deadline_ = bobo::time::millis() + kScanTimeoutMs;
      bump();
      rawSend("AT+INQUIRING");
      break;
    case OpKind::StopScan:
      scanning_ = false;
      bump();
      break;
    case OpKind::Speaker:
      restoreAfter_ = false;
      switchModeLocked(Mode::Speaker);
      voice::VoiceAudio::setAmplifier(true);
      break;
    case OpKind::ExitSpeaker:
      voice::VoiceAudio::setAmplifier(false);
      if (mode_.load() == Mode::Speaker) switchModeLocked(Mode::Local);
      break;
    case OpKind::PlayPause:
      rawSend("AT+PP=1");
      if (mode_.load() == Mode::Headset) streaming_ = !streaming_.load();
      break;
    case OpKind::Mode:
      switchModeLocked(op.device.addr[0] == '2' ? Mode::Headset : op.device.addr[0] == '3' ? Mode::Speaker : Mode::Local);
      break;
    case OpKind::Raw:
      rawSend(op.raw);
      break;
  }
}

void taskLoop(void*) {
  for (;;) {
    pumpUart();
    Op op;
    if (bobo::os::queue_recv(ops_, &op, bobo::os::ms(20))) {
      // An audio session may hold the lock while it waits for a reply only
      // this task reads: keep reading meanwhile.
      while (!bobo::os::mutex_lock(opLock_, bobo::os::ms(10))) pumpUart();
      runOp(op);
      bobo::os::mutex_unlock(opLock_);
    }
    const uint32_t deadline = deadline_.load();
    if (deadline && static_cast<int32_t>(bobo::time::millis() - deadline) > 0) {
      deadline_ = 0;
      if (link_.load() == Link::Connecting) {
        LOG_INF("BT", "connect timed out");
        clearCurrent();
        if (userConnect_.exchange(false)) setToast(StrId::STR_BT_TOAST_CONNECT_FAILED);
        setLink(Link::Idle);
      }
      if (scanning_.exchange(false)) bump();
    }
  }
}

bool ensureStarted() {
  if (!kSupported) return false;
  if (started_) return true;
  static std::atomic<bool> starting{false};
  if (starting.exchange(true)) {
    // Another task is starting it right now.
    for (int i = 0; i < 100 && !started_; ++i) bobo::os::sleep_ms(5);
    return started_;
  }
  lock_ = bobo::os::mutex_create();
  opLock_ = bobo::os::mutex_create();
  txLock_ = bobo::os::mutex_create();
  ops_ = bobo::os::queue_create(6, sizeof(Op));
  if (!lock_ || !opLock_ || !txLock_ || !ops_) {
    LOG_ERR("BT", "OOM: service");
    starting = false;
    return false;
  }
  uart.setRxBufferSize(1024);
  uart.begin(115200, SERIAL_8N1, kUartRx, kUartTx);
  started_ = true;
  taskHandle_ = task_.start(&taskLoop, "bt", nullptr, bobo::os::kPriorityAudioFeed, bobo::os::Core::Background);
  if (!taskHandle_) LOG_ERR("BT", "service task failed to start");
  return true;
}

void post(const OpKind kind, const Device* device = nullptr, const char* raw = nullptr) {
  if (!ensureStarted() || !taskHandle_) return;
  Op op{};
  op.kind = kind;
  if (device) op.device = *device;
  if (raw) snprintf(op.raw, sizeof(op.raw), "%s", raw);
  if (!bobo::os::queue_send(ops_, &op, bobo::os::kNoWait)) LOG_ERR("BT", "request queue full");
}

bool lastRemembered(Device& out) {
  if (!lock_) return false;
  Guard g(lock_);
  if (store().count == 0) return false;
  out = store().headsets[0];
  return true;
}

void rememberOnMainLoop(const Device& device) {
  auto& s = store();
  int at = s.count;
  for (int i = 0; i < s.count; ++i)
    if (!strcmp(s.headsets[i].addr, device.addr)) at = i;
  if (at == s.count && s.count < kMaxRemembered) ++s.count;
  if (at >= kMaxRemembered) at = kMaxRemembered - 1;  // full: the oldest goes
  for (int i = at; i > 0; --i) s.headsets[i] = s.headsets[i - 1];
  s.headsets[0] = device;
  // Keep a known name when the module reported only the address.
  if (!device.name[0]) {
    for (int i = 1; i < s.count; ++i)
      if (!strcmp(s.headsets[i].addr, device.addr)) snprintf(s.headsets[0].name, kNameLen + 1, "%s", s.headsets[i].name);
  }
}

uint32_t snapRate(const uint32_t hz) {
  static constexpr uint32_t kRates[] = {8000, 11025, 16000, 22050, 24000, 32000, 44100, 48000};
  uint32_t best = 0, diff = UINT32_MAX;
  for (const uint32_t r : kRates) {
    const uint32_t d = hz > r ? hz - r : r - hz;
    if (d < diff) diff = d, best = r;
  }
  return diff * 20 < best ? best : 0;  // within 5 %
}

// Debug: edges on the module's TX line (our RX pin) over ms, to tell a silent
// module from a receive path that lost it.
int rxLineEdges(const uint32_t ms) {
  pcnt_unit_config_t unitCfg = {};
  unitCfg.low_limit = -1;
  unitCfg.high_limit = 30000;
  pcnt_unit_handle_t unit = nullptr;
  if (pcnt_new_unit(&unitCfg, &unit) != ESP_OK) return -1;
  pcnt_chan_config_t chanCfg = {};
  chanCfg.edge_gpio_num = kUartRx;
  chanCfg.level_gpio_num = -1;
  pcnt_channel_handle_t chan = nullptr;
  int count = -1;
  if (pcnt_new_channel(unit, &chanCfg, &chan) == ESP_OK &&
      pcnt_channel_set_edge_action(chan, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD) == ESP_OK &&
      pcnt_unit_enable(unit) == ESP_OK) {
    pcnt_unit_clear_count(unit);
    pcnt_unit_start(unit);
    bobo::os::sleep_ms(ms);
    pcnt_unit_get_count(unit, &count);
    pcnt_unit_stop(unit);
    pcnt_unit_disable(unit);
  }
  if (chan) pcnt_del_channel(chan);
  pcnt_del_unit(unit);
  return count;
}

void printState() {
  Device cur;
  currentDevice(cur);
  logSerial.printf("BT_STATE hfp=%d mode=%d link=%d sco=%d streaming=%d phone=%d scanning=%d found=%d remembered=%d dev=%s name=%s rate=%u rx=%u\n",
                   hfp_.load() ? 1 : 0, static_cast<int>(mode_.load()), static_cast<int>(link_.load()), sco_.load() ? 1 : 0,
                   streaming_.load() ? 1 : 0, phone_.load() ? 1 : 0, scanning_.load() ? 1 : 0, foundCount(),
                   rememberedCount(), cur.addr, cur.name, unsigned(voice::voiceAudio().sampleRate()), unsigned(rxBytes_.load()));
}

}  // namespace

bool supported() { return kSupported; }

bool serviceRunning() { return started_.load(); }

bool headsetConnected() { return mode_.load() == Mode::Headset && link_.load() == Link::Connected; }

const char* headsetName() { return headsetConnected() ? nameOut_ : ""; }

Mode mode() { return mode_.load(); }
Link link() { return scanning_.load() && link_.load() == Link::Idle ? Link::Scanning : link_.load(); }
uint32_t revision() { return rev_.load(); }
bool scanning() { return scanning_.load(); }
bool phoneConnected() { return mode_.load() == Mode::Speaker && phone_.load(); }
const char* speakerName() { return speakerName_; }

void currentDevice(Device& out) {
  out = Device{};
  if (!lock_) return;
  Guard g(lock_);
  out = current_;
}

void connect(const Device& device) {
  if (strlen(device.addr) != kAddrLen) return;
  userConnect_ = true;
  restoreAfter_ = false;
  // Shown at once; the task confirms it.
  {
    if (!ensureStarted()) return;
    Guard g(lock_);
    current_ = device;
  }
  setLink(Link::Connecting);
  deadline_ = bobo::time::millis() + kConnectTimeoutMs + 2000;
  post(OpKind::Connect, &device);
}

bool connectLast() {
  if (!ensureStarted()) return false;
  Device last;
  if (!lastRemembered(last)) return false;
  connect(last);
  return true;
}

void disconnect() {
  if (!ensureStarted()) return;
  // Shown at once.
  clearCurrent();
  setLink(Link::Idle);
  deadline_ = 0;
  post(OpKind::Disconnect);
}

void startScan() {
  if (!ensureStarted()) return;
  {
    Guard g(lock_);
    foundCount_ = 0;
  }
  scanning_ = true;
  bump();
  post(OpKind::Scan);
}

void stopScan() { post(OpKind::StopScan); }

void enterSpeaker() { post(OpKind::Speaker); }

void exitSpeaker() { post(OpKind::ExitSpeaker); }

void playPause() { post(OpKind::PlayPause); }

int foundCount() {
  if (!lock_) return 0;
  Guard g(lock_);
  return foundCount_;
}

bool found(const int index, Device& out) {
  if (!lock_) return false;
  Guard g(lock_);
  if (index < 0 || index >= foundCount_) return false;
  out = found_[index];
  return true;
}

int rememberedCount() {
  if (!lock_) return store().count;
  Guard g(lock_);
  return store().count;
}

bool remembered(const int index, Device& out) {
  if (!lock_) {
    if (index < 0 || index >= store().count) return false;
    out = store().headsets[index];
    return true;
  }
  Guard g(lock_);
  if (index < 0 || index >= store().count) return false;
  out = store().headsets[index];
  return true;
}

bool rememberedHas(const char* addr) {
  Device d;
  for (int i = 0; remembered(i, d); ++i)
    if (!strcmp(d.addr, addr)) return true;
  return false;
}

void forget(const char* addr) {
  if (!ensureStarted()) return;
  bool connected = false;
  {
    Guard g(lock_);
    auto& s = store();
    for (int i = 0; i < s.count; ++i) {
      if (strcmp(s.headsets[i].addr, addr)) continue;
      for (int k = i; k + 1 < s.count; ++k) s.headsets[k] = s.headsets[k + 1];
      s.headsets[--s.count] = Device{};
      break;
    }
    connected = !strcmp(current_.addr, addr);
  }
  store().saveToFile();
  bump();
  if (connected) disconnect();
}

// --- Audio sessions --------------------------------------------------------

Route sessionRoute(const bool wantsMic) {
  if (!headsetConnected()) return Route::Local;
  if (!wantsMic) return Route::Headset;
  return SETTINGS.btAiHeadsetMic ? Route::HeadsetMic : Route::Local;
}

uint32_t sampleRate(const Route route) {
  if (route == Route::Local) return kLocalRate;
  const uint32_t measured = headsetRate_.load();
  return measured ? measured : kLocalRate;
}

void prepareSession(const bool wantsMic) {
  if (!ensureStarted()) return;
  if (sessionRoute(wantsMic) != Route::Local) return;
  // Mode 1 makes the module drive the I2S clocks (vendor BtDefaultModeTask);
  // startSession() sends AT+MODE=1 once the module has had its 0.7 s.
  Guard g(opLock_);
  rawSend("AT+RX=2");
  preparedAt_ = bobo::time::millis();
}

Route startSession(const bool wantsMic) {
  if (!ensureStarted()) return Route::Local;
  Route route = sessionRoute(wantsMic);
  Guard g(opLock_);
  if (route == Route::HeadsetMic && !hfp_.load()) {
    // No hands-free link (SLC CONNECT TIMEOUT): the headset has no usable mic.
    LOG_INF("BT", "headset has no hands-free link: device speaker");
    route = Route::Local;
  }
  if (route == Route::HeadsetMic) {
    // Vendor call_mode_task: pause the music stream, then open SCO.
    if (!sco_.load()) {
      if (streaming_.exchange(false)) {
        rawSend("AT+PP=1");
        waitMs(200);
      }
      rawSend("AT+BTSCO=1");
      if (!waitUntil([] { return sco_.load(); }, kScoTimeoutMs)) {
        LOG_INF("BT", "headset mic (SCO) did not open: device speaker");
        route = Route::Local;
      }
    }
  } else if (route == Route::Headset) {
    // Vendor music_mode_task: close SCO, then (re)start the music stream.
    if (sco_.load()) {
      rawSend("AT+BTSCO=0");
      waitMs(200);
    }
    if (!streaming_.exchange(true)) rawSend("AT+PP=1");
  }
  if (route != Route::Local) {
    // The module clocks the bus at the link's rate: measure it once it runs.
    uint32_t hz = 0;
    for (int i = 0; i < 15 && !hz; ++i) {
      hz = voice::VoiceAudio::measureFrameRate(100);
      if (!hz) waitMs(100);
    }
    if (hz) hz = voice::VoiceAudio::measureFrameRate(250);
    const uint32_t rate = snapRate(hz);
    LOG_INF("BT", "headset bus: %u frames/s -> %u Hz", unsigned(hz), unsigned(rate));
    if (route == Route::HeadsetMic && rate != kLocalRate) {
      // Voice chat resamples for 16 kHz (VoiceAudio::kSampleRate).
      LOG_INF("BT", "headset mic link is not 16 kHz: device speaker");
      route = Route::Local;
    } else if (rate) {
      headsetRate_ = rate;
    } else {
      LOG_INF("BT", "headset route has no I2S clock: device speaker");
      route = Route::Local;
    }
  }
  if (route == Route::Local) {
    const Mode was = mode_.load();
    const bool hadHeadset = headsetConnected();
    if (was == Mode::Speaker) setToast(StrId::STR_BT_TOAST_SPEAKER_OFF);
    if (hadHeadset) {
      setToast(StrId::STR_BT_TOAST_LOCAL);
      restoreAfter_ = true;
    }
    const uint32_t sentAt = preparedAt_.exchange(0);
    // A first line sent while the module was elsewhere is resent.
    switchModeLocked(Mode::Local, (was == Mode::Local || was == Mode::Unknown) ? sentAt : 0);
    voice::VoiceAudio::setAmplifier(false);
  }
  return route;
}

void endSession() {
  preparedAt_ = 0;
  if (!started_) return;
  if (sco_.load() && mode_.load() == Mode::Headset) {
    Guard g(opLock_);
    rawSend("AT+BTSCO=0");
    sco_ = false;
  }
  if (restoreAfter_.exchange(false) && SETTINGS.btAutoConnect) {
    Device last;
    if (lastRemembered(last)) {
      // Back to the headset the chat had to leave.
      {
        Guard g(lock_);
        current_ = last;
      }
      setLink(Link::Connecting);
      deadline_ = bobo::time::millis() + kConnectTimeoutMs + 2000;  // as connect(): the op may not get to AT+CONNECT
      post(OpKind::Connect, &last);
    }
  }
}

void sendAt(const char* cmd) {
  if (!ensureStarted()) return;
  rawSend(cmd);
}

// --- Main loop -------------------------------------------------------------

bool service(GfxRenderer& renderer) {
  if (!kSupported) return false;
  static bool loaded = false;
  static uint32_t bootAt = 0;
  static bool bootReconnectDone = false;
  static uint32_t toastAt = 0;
  if (!loaded) {
    loaded = true;
    bootAt = bobo::time::millis();
    store().loadFromFile();
  }
  if (!bootReconnectDone && bobo::time::millis() - bootAt >= kBootReconnectDelayMs) {
    bootReconnectDone = true;
    if (SETTINGS.btAutoConnect && store().resume && store().count > 0) {
      LOG_INF("BT", "reconnecting %s after boot", store().headsets[0].addr);
      connectLast();
      userConnect_ = false;
    }
  }
  if (started_) {
    bool save = false;
    Device remember;
    bool doRemember = false;
    {
      Guard g(lock_);
      if (rememberPending_) {
        rememberPending_ = false;
        remember = rememberDevice_;
        doRemember = true;
      }
    }
    if (doRemember) {
      {
        Guard g(lock_);
        rememberOnMainLoop(remember);
      }
      bump();
      save = true;
    }
    const int8_t resume = resumePending_.exchange(-1);
    if (resume >= 0 && store().resume != (resume != 0)) {
      store().resume = resume != 0;
      save = true;
    }
    if (save) store().saveToFile();
  }

  if (toastAt && bobo::time::millis() - toastAt >= kToastMs) {
    toastAt = 0;
    activityManager.requestUpdate();  // repaint the screen under the toast
  }
  const StrId toast = toast_.exchange(StrId::STR_NONE_OPT);
  if (toast != StrId::STR_NONE_OPT && !activityManager.isReaderActivity()) {
    RenderLock lock;
    GUI.drawPopup(renderer, I18N.get(toast));
    toastAt = bobo::time::millis();
  }
  // The header's headphone glyph follows the link (never repaint a book page
  // for it: the reader's status bar picks it up on the next turn).
  if (linkChanged_.exchange(false) && !toastAt && !activityManager.isReaderActivity()) {
    activityManager.requestUpdate();
  }
  const Link l = link_.load();
  return l == Link::Connecting || scanning_.load();
}

void shutdown() {
  if (!started_) return;
  const Mode m = mode_.load();
  if (m == Mode::Local) return;
  // Back to mode 1, headset dropped; the sleep then cuts its rail (E-Ink 4: sleepPeripherals()).
  // A headset still connected comes back after the wake (BtStore::resume).
  if (headsetConnected() && !store().resume) {
    store().resume = true;
    store().saveToFile();
  }
  Guard g(opLock_);
  voice::VoiceAudio::setAmplifier(false);
  switchModeLocked(Mode::Local);
}

void serialCommand(const char* arg) {
  if (!kSupported) {
    logSerial.println("BT_ERR:unsupported");
    return;
  }
  if (!ensureStarted()) {
    logSerial.println("BT_ERR:start");
    return;
  }
  if (!strncmp(arg, "AT:", 3)) {
    echoUntil_ = bobo::time::millis() + 3000;
    post(OpKind::Raw, nullptr, arg + 3);
    logSerial.printf("BT_TX:%s\n", arg + 3);
  } else if (!strcmp(arg, "SCAN")) {
    startScan();
    logSerial.println("BT_SCAN");
  } else if (!strcmp(arg, "FOUND")) {
    Device d;
    for (int i = 0; found(i, d); ++i) logSerial.printf("BT_FOUND:%s:%s\n", d.addr, d.name);
    logSerial.printf("BT_FOUND_END:%d scanning=%d\n", foundCount(), scanning() ? 1 : 0);
  } else if (!strncmp(arg, "CONNECT:", 8)) {
    Device d;
    snprintf(d.addr, sizeof(d.addr), "%s", arg + 8);
    for (int i = 0; i < foundCount(); ++i) {
      Device f;
      if (found(i, f) && !strcmp(f.addr, d.addr)) d = f;
    }
    connect(d);
    logSerial.printf("BT_CONNECT:%s\n", d.addr);
  } else if (!strcmp(arg, "DISCONNECT")) {
    disconnect();
    logSerial.println("BT_DISCONNECT");
  } else if (!strncmp(arg, "MODE:", 5)) {
    Device d;
    d.addr[0] = arg[5];
    post(OpKind::Mode, &d);
    logSerial.printf("BT_MODE:%c\n", arg[5]);
  } else if (!strncmp(arg, "RATE", 4)) {
    // RATE[:ms]: the I2S frame and bit clocks the module drives right now.
    const int ms = arg[4] == ':' ? atoi(arg + 5) : 500;
    const uint32_t ws = voice::VoiceAudio::measureFrameRate(ms > 0 ? ms : 500);
    const uint32_t bclk = voice::VoiceAudio::measureBitClock();
    logSerial.printf("BT_RATE ws=%u bclk=%u bits/frame=%u\n", unsigned(ws), unsigned(bclk),
                     ws ? unsigned((bclk + ws / 2) / ws) : 0u);
  } else if (!strcmp(arg, "STATE")) {
    printState();
  } else if (!strncmp(arg, "RXLINE:", 7)) {
    // RXLINE:<AT command>: sends it and counts edges on the module's TX line.
    rawSend(arg + 7);
    logSerial.printf("BT_RXLINE edges=%d rx=%u\n", rxLineEdges(800), unsigned(rxBytes_.load()));
  } else if (!strcmp(arg, "RESET")) {
    // Power-cycle the module, then mode 1.
    Guard g(opLock_);
    const bool ok = powerCycleLocked();
    if (ok) switchModeLocked(Mode::Local);
    logSerial.printf("BT_RESET:%d rx=%u\n", ok ? 1 : 0, unsigned(rxBytes_.load()));
  } else if (!strcmp(arg, "UART_RESET")) {
    // Re-open the UART (debug: a receive path that stopped).
    Guard g(txLock_);
    uart.end();
    uart.setRxBufferSize(1024);
    uart.begin(115200, SERIAL_8N1, kUartRx, kUartTx);
    logSerial.println("BT_UART_RESET");
  } else if (!strncmp(arg, "PROBE", 5)) {
    // PROBE[:ms]: the word clock every 250 ms (does it run, when does it start).
    const int ms = arg[5] == ':' ? atoi(arg + 6) : 3000;
    for (int t = 0; t < ms; t += 250)
      logSerial.printf("BT_PROBE t=%d ws=%u\n", t, unsigned(voice::VoiceAudio::measureFrameRate(200)));
  } else if (!strncmp(arg, "FORGET:", 7)) {
    forget(arg + 7);
    logSerial.println("BT_FORGET");
  } else if (!strncmp(arg, "FAKE:", 5)) {
    // UI review only, no radio: FAKE:<addr>:<name> shows that headset as
    // connected (and remembers it); FAKE:CONNECTING:<addr>:<name> as being
    // connected; FAKE:OFF ends it (mode 1).
    const char* spec = arg + 5;
    if (!strcmp(spec, "OFF")) {
      disconnect();
    } else {
      const bool connecting = !strncmp(spec, "CONNECTING:", 11);
      if (connecting) spec += 11;
      Device d;
      snprintf(d.addr, sizeof(d.addr), "%.12s", spec);
      if (strlen(spec) > kAddrLen + 1) utf8CopyTruncated(d.name, sizeof(d.name), spec + kAddrLen + 1);
      {
        Guard g(lock_);
        current_ = d;
      }
      mode_ = Mode::Headset;
      if (connecting) {
        setLink(Link::Connecting);
      } else {
        onConnected();
      }
    }
    printState();
  } else {
    logSerial.println("BT_ERR:unknown");
  }
}

}  // namespace bt
