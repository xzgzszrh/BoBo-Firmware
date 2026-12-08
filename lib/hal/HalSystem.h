#pragma once

#include <cstdint>
#include <string>

namespace HalSystem {
struct StackFrame {
  uint32_t sp;
  uint32_t spp[8];
};

// The ELF app in front (or the last one since boot), kept in RTC memory across
// a panic reset so the crash report can name it and map its addresses back to
// its app.debug.elf (app-sdk/tools/bobo.py crash --symbolize). ElfAppActivity
// fills it in when it loads an app.
struct AppRegion {
  uint32_t link;  // the region's address in app.elf / app.debug.elf
  uint32_t addr;  // where it is in memory (code: the address it executes at)
  uint32_t size;
};
struct AppRecord {
  static constexpr int kMaxRegions = 5;
  char id[49];
  char version[24];
  uint8_t sha256[32];  // of app.elf as loaded
  AppRegion regions[kMaxRegions];  // regions[0] is the code
  uint8_t regionCount;
  bool running;  // app_main had not returned yet
  uint32_t startedMs;
};

void begin();

// Dump panic info to SD card if necessary
void checkPanic();
void clearPanic();

std::string getPanicInfo(bool full = false);
// The crash report for tools: panic reason, registers, backtrace, the app
// record, the stack window and the last log lines (sdpaths::kCrashReportJson).
std::string getPanicJson();
bool isRebootFromPanic();

void setApp(const AppRecord& record);
void setAppRunning(bool running);
}  // namespace HalSystem
