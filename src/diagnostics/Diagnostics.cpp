#include "Diagnostics.h"
#include "apps/WeReadInstall.h"

#include <HalMemory.h>
#include <HalPowerManager.h>
#include <bobo/storage.h>
#include <HalSystem.h>
#include <Logging.h>
#include <Memory.h>
#include <WeReadStore.h>
#include <bobo/net_wifi.h>
#include <esp_system.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#include <bobo/net.h>
#include "activities/weread/WeReadSkillClient.h"
#include "network/BoBoCloud.h"
#include "network/FirmwareBoardTag.h"
#include <bobo/time.h>
namespace support {
namespace {
bool enabled = false;
std::atomic<bool> active{false};
// Allocated only for an explicit USB export, not on the small loop-task stack.
std::unique_ptr<char[]> usbBuffer;
size_t usbSize = 0, usbOffset = 0;
uint32_t usbStarted = 0;
uint8_t usbPhase = 0;
void heap(JsonObject root, const HalMemory::HeapStats& stats) {
  root["freeBytes"] = stats.freeBytes;
  root["totalBytes"] = stats.totalBytes;
  root["minFreeBytes"] = stats.minFreeBytes;
  root["largestBlockBytes"] = stats.largestBlockBytes;
}
}  // namespace

void snapshot(JsonObject root) {
  root["schemaVersion"] = 1;
  auto device = root["device"].to<JsonObject>();
  device["board"] = std::string(board_tag::boardName(), board_tag::boardNameLen());
  device["firmwareVersion"] = bobocloud::firmwareVersion();
  device["firmwareBuild"] = bobocloud::firmwareBuild();
  device["uptimeMs"] = bobo::time::millis();
  device["resetReason"] = static_cast<int>(esp_reset_reason());
  device["batteryPercent"] = powerManager.getBatteryPercentage();
  auto memory = root["memory"].to<JsonObject>();
  heap(memory["internal"].to<JsonObject>(), HalMemory::getInternalHeap());
  heap(memory["psram"].to<JsonObject>(), HalMemory::getPsramHeap());
  root["storage"]["ready"] = bobo::storage::ready();
  root["network"]["connected"] = bobo::net::online();
  root["network"]["status"] = static_cast<int>(bobo::net::wifi::status());
  if (weread::installed()) {
    root["auth"]["wereadConfigured"] = WeReadStore::hasCachedSession();
    root["auth"]["wereadStateKnown"] = WeReadStore::cachedSessionKnown();
    root["auth"]["skillConfigured"] = WeReadSkill::Client::getInstance().isAvailable();
  }
  const auto cloud = bobocloud::status();
  root["auth"]["boboBound"] = cloud.bound;
  root["auth"]["boboRegistered"] = cloud.registered;
  root["auth"]["lastCheckinOk"] = cloud.lastCheckinOk;
  // Even panic text may contain registers, memory, filenames and account data.
  root["crash"] = HalSystem::isRebootFromPanic() ? "panic-reset; raw dump excluded" : "no-panic-reset";
  // A bounded cold-path buffer avoids a 2 KB loop-task stack allocation.
  auto logs = makeUniqueNoThrow<char[]>(2048);
  if (logs && copyEventLog(logs.get(), 2048))
    root["logs"] = logs.get();
  else
    root["logs"] = "policy=structured-events-only; rawLogs=excluded; collection=unavailable";
}

bool usbEnabled() { return enabled; }
void setUsbEnabled(bool value) {
  enabled = value;
  if (!value) stopUsb();
}
void setUiActive(bool value) { active.store(value); }
bool uiActive() { return active.load(); }
void stopUsb() {
  usbBuffer.reset();
  usbSize = usbOffset = 0;
}
void requestUsbSnapshot() {
  if (!enabled || usbBuffer) return;
  // No SD files are opened or written anywhere in this path.
  usbBuffer = makeUniqueNoThrow<char[]>(MAX_SNAPSHOT);
  if (!usbBuffer) {
    LOG_ERR("DIAG", "OOM: USB snapshot");
    return;
  }
  record(Event::UsbExport);
  JsonDocument doc;
  snapshot(doc.to<JsonObject>());
  const size_t size = measureJson(doc);
  if (doc.overflowed() || size >= MAX_SNAPSHOT) {
    stopUsb();
    return;
  }
  usbSize = serializeJson(doc, usbBuffer.get(), MAX_SNAPSHOT);
  usbOffset = 0;
  usbPhase = 0;
  usbStarted = bobo::time::millis();
}
void pumpUsb() {
  if (!usbBuffer) return;
  if (!enabled || bobo::time::millis() - usbStarted > 10000) {
    stopUsb();
    return;
  }
  // Each frame is one bounded write. Hex payload + offsets let receivers
  // ignore unrelated legacy logs, rather than accidentally exporting them.
  char frame[112];
  size_t bytes = 0;
  int length = 0;
  if (usbPhase == 0) {
    length = snprintf(frame, sizeof(frame), "\nBOBO_DIAG_BEGIN:1:%u\n", static_cast<unsigned>(usbSize));
  } else if (usbOffset < usbSize) {
    bytes = std::min<size_t>(32, usbSize - usbOffset);
    length = snprintf(frame, sizeof(frame), "\nBOBO_DIAG_DATA:%u:", static_cast<unsigned>(usbOffset));
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < bytes; ++i) {
      const auto b = static_cast<unsigned char>(usbBuffer[usbOffset + i]);
      frame[length++] = hex[b >> 4];
      frame[length++] = hex[b & 15];
    }
    frame[length++] = '\n';
  } else {
    length = snprintf(frame, sizeof(frame), "\nBOBO_DIAG_END:%u\n", static_cast<unsigned>(usbSize));
  }
  if (logSerial.availableForWrite() < length) return;
  if (logSerial.write(reinterpret_cast<const uint8_t*>(frame), length) != static_cast<size_t>(length)) {
    stopUsb();  // Incomplete streams never receive an END frame.
    return;
  }
  if (usbPhase == 0)
    usbPhase = 1;
  else if (bytes)
    usbOffset += bytes;
  else
    stopUsb();
}
}  // namespace support
