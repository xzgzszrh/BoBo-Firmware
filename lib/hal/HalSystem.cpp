#include "HalSystem.h"

#include <string>

#include "Arduino.h"
#include <bobo/storage.h>
#include "Logging.h"
#include "SdPaths.h"
#include "esp_debug_helpers.h"
#include "esp_memory_utils.h"
#include "esp_private/esp_cpu_internal.h"
#include "esp_private/esp_system_attr.h"
#include "esp_private/panic_internal.h"
#if !__riscv
#include <esp_cpu_utils.h>    // esp_cpu_process_stack_pc for the backtrace below
#include <xtensa_context.h>  // XtExcFrame for the stack capture below
#endif

#define MAX_PANIC_STACK_DEPTH 32
#define PANIC_CAPTURE_MAGIC 0x50414E49u

RTC_NOINIT_ATTR char panicMessage[256];
RTC_NOINIT_ATTR HalSystem::StackFrame panicStack[MAX_PANIC_STACK_DEPTH];
// RTC_NOINIT is uninitialized on cold boot, so only this exact marker proves a
// panic diagnostic was captured before the reset.
RTC_NOINIT_ATTR volatile uint32_t panicCaptureMarker;

// The faulting registers and (Xtensa) the unwound call chain, and the ELF app
// in front (HalSystem::setApp): the crash report names the app and tools map
// its addresses back to source (app-sdk/tools/bobo.py crash --symbolize).
#define PANIC_REGS_MAGIC 0x52454753u
#define PANIC_APP_MAGIC 0x41505052u
#define MAX_PANIC_BACKTRACE 16
struct PanicRegs {
  uint32_t valid;
  uint32_t pc, ra, sp, cause, vaddr;
  uint32_t backtrace[MAX_PANIC_BACKTRACE];
  uint32_t backtraceCount;
};
RTC_NOINIT_ATTR PanicRegs panicRegs;
RTC_NOINIT_ATTR HalSystem::AppRecord panicApp;
RTC_NOINIT_ATTR volatile uint32_t panicAppMagic;

extern "C" {

void __real_panic_abort(const char* message);
void __real_panic_print_backtrace(const void* frame, int core);

static DRAM_ATTR const char PANIC_REASON_UNKNOWN[] = "(unknown panic reason)";
void IRAM_ATTR __wrap_panic_abort(const char* message) {
  if (!message) message = PANIC_REASON_UNKNOWN;
  // IRAM-safe bounded copy (strncpy is not IRAM-safe in panic context)
  int i = 0;
  for (; i < (int)sizeof(panicMessage) - 1 && message[i]; i++) {
    panicMessage[i] = message[i];
  }
  panicMessage[i] = '\0';
  panicCaptureMarker = PANIC_CAPTURE_MAGIC;

  __real_panic_abort(message);
}

void IRAM_ATTR __wrap_panic_print_backtrace(const void* frame, int core) {
  if (!frame) {
    __real_panic_print_backtrace(frame, core);
    return;
  }

  // Registers first: a stack pointer the window dump below rejects still
  // leaves the PC.
#if __riscv
  const RvExcFrame* regs = (const RvExcFrame*)frame;
  panicRegs.pc = regs->mepc;
  panicRegs.ra = regs->ra;
  panicRegs.sp = regs->sp;
  panicRegs.cause = regs->mcause;
  panicRegs.vaddr = regs->mtval;
  panicRegs.backtraceCount = 0;  // no unwinder without frame pointers: tools scan the stack window
#else
  const XtExcFrame* regs = (const XtExcFrame*)frame;
  panicRegs.pc = regs->pc;
  panicRegs.ra = regs->a0;
  panicRegs.sp = regs->a1;
  panicRegs.cause = regs->exccause;
  panicRegs.vaddr = regs->excvaddr;
  // The call chain the IDF prints as "Backtrace:": windowed frames unwind
  // without debug info. Entry 0 is the faulting PC, the rest are call sites.
  esp_backtrace_frame_t walk = {};
  walk.pc = regs->pc;
  walk.sp = regs->a1;
  walk.next_pc = regs->a0;
  walk.exc_frame = frame;
  uint32_t frames = 0;
  panicRegs.backtrace[frames++] = regs->pc;
  while (frames < MAX_PANIC_BACKTRACE && walk.next_pc != 0 && esp_stack_ptr_is_sane(walk.sp) &&
         esp_backtrace_get_next_frame(&walk)) {
    panicRegs.backtrace[frames++] = esp_cpu_process_stack_pc(walk.pc);
  }
  panicRegs.backtraceCount = frames;
#endif
  panicRegs.valid = PANIC_REGS_MAGIC;

  for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH; i++) {
    panicStack[i].sp = 0;
  }

  // Stack window dump, mirroring components/esp_system/port/arch/*/panic_arch.c.
  // Hardware exceptions never reach __wrap_panic_abort, so on both
  // architectures this dump is the only diagnostic a crash leaves on-device.
#if __riscv
  const uint32_t sp = (uint32_t)((RvExcFrame*)frame)->sp;
#else
  const uint32_t sp = (uint32_t)((XtExcFrame*)frame)->a1;
#endif
  constexpr uint32_t captureBytes = 1024;
  if (!esp_stack_ptr_is_sane(sp) || sp > UINT32_MAX - captureBytes ||
      !esp_ptr_in_dram(reinterpret_cast<const void*>(sp + captureBytes - 1))) {
    __real_panic_print_backtrace(frame, core);
    return;
  }
  const int per_line = 8;
  int depth = 0;
  for (int x = 0; x < captureBytes; x += per_line * sizeof(uint32_t)) {
    uint32_t* spp = (uint32_t*)(sp + x);
    panicStack[depth].sp = sp + x;
    for (int y = 0; y < per_line; y++) {
      panicStack[depth].spp[y] = spp[y];
    }

    depth++;
    if (depth >= MAX_PANIC_STACK_DEPTH) {
      break;
    }
  }
  panicCaptureMarker = PANIC_CAPTURE_MAGIC;

  __real_panic_print_backtrace(frame, core);
}
}

namespace HalSystem {

void begin() {
  // On a panic reboot, preserve diagnostics until checkPanic() has tried to write them to the SD card.
  // Ordinary boots clear any stale retained diagnostics.
  if (!isRebootFromPanic()) {
    clearPanic();
  } else {
    // Panic reboot: preserve logs and panic info, but clamp logHead in case the
    // panic occurred before begin() ever ran (e.g. in a static constructor).
    // If logHead was out of range, logMessages is also garbage — clear it so
    // getLastLogs() does not dump corrupt data into the crash report.
    if (sanitizeLogHead()) {
      clearLastLogs();
    }
  }
}

void checkPanic() {
  if (isRebootFromPanic()) {
    auto panicInfo = getPanicInfo(true);
    // The JSON twin first: tools read it (dev protocol crash.get).
    const std::string json = getPanicJson();
    if (auto twin = bobo::storage::open(sdpaths::kCrashReportJson, O_WRONLY | O_CREAT | O_TRUNC)) {
      twin.write(json.data(), json.size());
      twin.close();
    }
    auto file = bobo::storage::open(sdpaths::kCrashReport, O_WRONLY | O_CREAT | O_TRUNC);
    if (file) {
      const size_t written = file.write(panicInfo.c_str(), panicInfo.size());
      file.close();
      if (written == panicInfo.size()) {
        // Keep the crash data for CrashActivity, but mark it consumed so a
        // later watchdog reset cannot be mistaken for this panic.
        panicCaptureMarker = 0;
        LOG_INF("SYS", "Dumped panic info to SD card");
      } else {
        LOG_ERR("SYS", "Failed to write complete crash report (%zu of %zu bytes)", written, panicInfo.size());
      }
    } else {
      LOG_ERR("SYS", "Failed to open crash_report.txt for writing");
    }
  }
}

void clearPanic() {
  panicCaptureMarker = 0;
  panicMessage[0] = '\0';
  panicRegs.valid = 0;
  panicAppMagic = 0;
  for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH; i++) {
    panicStack[i].sp = 0;
  }
  clearLastLogs();
}

namespace {

std::string hex32(const uint32_t value) {
  char buffer[11];
  snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned>(value));
  return buffer;
}

bool appRecorded() { return panicAppMagic == PANIC_APP_MAGIC && panicApp.regionCount <= AppRecord::kMaxRegions; }

bool inAppCode(const uint32_t address) {
  if (!appRecorded() || panicApp.regionCount == 0) return false;
  const AppRegion& code = panicApp.regions[0];
  return address >= code.addr && address - code.addr < code.size;
}

std::string sha256Hex(const uint8_t* digest) {
  std::string out;
  char two[3];
  for (int i = 0; i < 32; ++i) {
    snprintf(two, sizeof(two), "%02x", digest[i]);
    out += two;
  }
  return out;
}

// The registers and the app lines of the text report.
std::string appSummary() {
  std::string out;
  if (panicRegs.valid == PANIC_REGS_MAGIC) {
    out += "\n\nRegisters: PC=" + hex32(panicRegs.pc) + " RA=" + hex32(panicRegs.ra) + " SP=" + hex32(panicRegs.sp) +
           " cause=" + std::to_string(panicRegs.cause) + " addr=" + hex32(panicRegs.vaddr);
    if (panicRegs.backtraceCount && panicRegs.backtraceCount <= MAX_PANIC_BACKTRACE) {
      out += "\nBacktrace:";
      for (uint32_t i = 0; i < panicRegs.backtraceCount; ++i) out += " " + hex32(panicRegs.backtrace[i]);
    }
  }
  if (appRecorded()) {
    panicApp.id[sizeof(panicApp.id) - 1] = '\0';
    panicApp.version[sizeof(panicApp.version) - 1] = '\0';
    out += "\n\nApp: " + std::string(panicApp.id) + " " + panicApp.version +
           (panicApp.running ? " (running)" : " (exited)") + " sha256=" + sha256Hex(panicApp.sha256);
    for (int i = 0; i < panicApp.regionCount; ++i)
      out += "\n  region " + std::to_string(i) + ": " + hex32(panicApp.regions[i].addr) + " size " +
             std::to_string(panicApp.regions[i].size) + " = app.elf " + hex32(panicApp.regions[i].link);
    if (panicRegs.valid == PANIC_REGS_MAGIC)
      out += inAppCode(panicRegs.pc) ? "\nThe PC is in the app's code." : "\nThe PC is not in the app's code.";
  }
  return out;
}

void appendJsonString(std::string& out, const char* text, const size_t cap) {
  out += '"';
  for (size_t i = 0; i < cap && text[i]; ++i) {
    const unsigned char c = static_cast<unsigned char>(text[i]);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += static_cast<char>(c);
    } else if (c == '\n') {
      out += "\\n";
    } else if (c < 0x20) {
      char esc[8];
      snprintf(esc, sizeof(esc), "\\u%04x", c);
      out += esc;
    } else {
      out += static_cast<char>(c);
    }
  }
  out += '"';
}

}  // namespace

static const char* resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_PANIC:
      return "PANIC (exception/abort)";
    case ESP_RST_CPU_LOCKUP:
      return "CPU_LOCKUP";
    case ESP_RST_INT_WDT:
      return "INT_WDT";
    case ESP_RST_TASK_WDT:
      return "TASK_WDT";
    case ESP_RST_WDT:
      return "WDT (other)";
    case ESP_RST_BROWNOUT:
      return "BROWNOUT";
    case ESP_RST_POWERON:
      return "POWERON";
    case ESP_RST_SW:
      return "SW";
    case ESP_RST_DEEPSLEEP:
      return "DEEPSLEEP";
    default:
      return "OTHER";
  }
}

std::string getPanicInfo(bool full) {
  if (!full) {
    return panicMessage;
  } else {
    std::string info;

    info += "BoBo version: " CROSSPOINT_VERSION;
    // A lockup or hardware watchdog resets without running any panic hook, so
    // the reason and stack come back empty; the reset cause is then the only
    // way to tell those apart from a true panic.
    info += "\n\nReset reason: " + std::string(resetReasonName(esp_reset_reason()));
    info += "\n\nPanic reason: " + std::string(panicMessage);
    info += appSummary();
    info += "\n\nLast logs:\n" + getLastLogs();
    info += "\n\nStack memory:\n";

    auto toHex = [](uint32_t value) {
      char buffer[9];
      snprintf(buffer, sizeof(buffer), "%08X", value);
      return std::string(buffer);
    };
    for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH; i++) {
      if (panicStack[i].sp == 0) {
        break;
      }
      info += "0x" + toHex(panicStack[i].sp) + ": ";
      for (size_t j = 0; j < 8; j++) {
        info += "0x" + toHex(panicStack[i].spp[j]) + " ";
      }
      info += "\n";
    }

    return info;
  }
}

void setApp(const AppRecord& record) {
  panicApp = record;
  panicApp.id[sizeof(panicApp.id) - 1] = '\0';
  panicApp.version[sizeof(panicApp.version) - 1] = '\0';
  if (panicApp.regionCount > AppRecord::kMaxRegions) panicApp.regionCount = AppRecord::kMaxRegions;
  panicAppMagic = PANIC_APP_MAGIC;
}

void setAppRunning(const bool running) {
  if (panicAppMagic == PANIC_APP_MAGIC) panicApp.running = running;
}

std::string getPanicJson() {
  std::string out = "{\"version\":";
  appendJsonString(out, CROSSPOINT_VERSION, 64);
#if __riscv
  out += ",\"arch\":\"riscv\"";
#else
  out += ",\"arch\":\"xtensa\"";
#endif
  out += ",\"reset_reason\":";
  appendJsonString(out, resetReasonName(esp_reset_reason()), 64);
  out += ",\"panic_reason\":";
  appendJsonString(out, panicMessage, sizeof(panicMessage));
  if (panicRegs.valid == PANIC_REGS_MAGIC) {
    out += ",\"regs\":{\"pc\":\"" + hex32(panicRegs.pc) + "\",\"ra\":\"" + hex32(panicRegs.ra) + "\",\"sp\":\"" +
           hex32(panicRegs.sp) + "\",\"cause\":" + std::to_string(panicRegs.cause) + ",\"vaddr\":\"" +
           hex32(panicRegs.vaddr) + "\"}";
    out += ",\"backtrace\":[";
    const uint32_t n = panicRegs.backtraceCount <= MAX_PANIC_BACKTRACE ? panicRegs.backtraceCount : 0;
    for (uint32_t i = 0; i < n; ++i) out += std::string(i ? "," : "") + "\"" + hex32(panicRegs.backtrace[i]) + "\"";
    out += "]";
    out += std::string(",\"in_app\":") + (inAppCode(panicRegs.pc) ? "true" : "false");
  }
  if (appRecorded()) {
    out += ",\"app\":{\"id\":";
    appendJsonString(out, panicApp.id, sizeof(panicApp.id));
    out += ",\"version\":";
    appendJsonString(out, panicApp.version, sizeof(panicApp.version));
    out += ",\"sha256\":\"" + sha256Hex(panicApp.sha256) + "\"";
    out += std::string(",\"running\":") + (panicApp.running ? "true" : "false");
    out += ",\"regions\":[";
    for (int i = 0; i < panicApp.regionCount; ++i) {
      const AppRegion& r = panicApp.regions[i];
      out += std::string(i ? "," : "") + "{\"addr\":\"" + hex32(r.addr) + "\",\"size\":" + std::to_string(r.size) +
             ",\"link\":\"" + hex32(r.link) + "\"}";
    }
    out += "]}";
  }
  out += ",\"stack\":[";
  for (size_t i = 0; i < MAX_PANIC_STACK_DEPTH && panicStack[i].sp != 0; i++) {
    out += std::string(i ? "," : "") + "{\"sp\":\"" + hex32(panicStack[i].sp) + "\",\"words\":[";
    for (size_t j = 0; j < 8; j++) out += std::string(j ? "," : "") + "\"" + hex32(panicStack[i].spp[j]) + "\"";
    out += "]}";
  }
  out += "],\"logs\":";
  const std::string logs = getLastLogs();
  appendJsonString(out, logs.c_str(), logs.size());
  out += "}\n";
  return out;
}

bool isRebootFromPanic() {
  const auto resetReason = esp_reset_reason();
  if (resetReason == ESP_RST_PANIC || resetReason == ESP_RST_CPU_LOCKUP) {
    return true;
  }

  const bool watchdogReset =
      resetReason == ESP_RST_INT_WDT || resetReason == ESP_RST_TASK_WDT || resetReason == ESP_RST_WDT;
  return watchdogReset && panicCaptureMarker == PANIC_CAPTURE_MAGIC;
}

}  // namespace HalSystem
