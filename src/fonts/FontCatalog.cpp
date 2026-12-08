// fonts.json (v2): fetch it to the card, then parse it into FontCatalogEntry rows.
#include "FontCatalog.h"

#include <cstdint>  // (was <Arduino.h>: nothing of the Arduino core is used here)
#include <ArduinoJson.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <SdPaths.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "FontInstaller.h"
#include "FontSource.h"
#include <bobo/net.h>
#include <bobo/net_download.h>
#include <bobo/net_http.h>
#include <bobo/os.h>
#include <bobo/sys.h>
#include <bobo/time.h>

#include <atomic>
#include <string>
namespace {
constexpr const char* kManifestTmp = sdpaths::kFontManifestTmp;
constexpr int kManifestVersion = 2;

// --- fonts.json fetch worker (2.5.5; see FontCatalog::startFetch) ---
constexpr uint32_t kFetchStack = 12 * 1024;    // TLS, like the font download worker (fonts/FontDownloadTask)
constexpr uint32_t kLinkWaitMs = 15000;        // the downloader's own wait for the link
constexpr int kFetchOpTimeoutMs = 20000;       // each socket operation (connect, handshake, one read); was 60 s
constexpr uint32_t kFetchDeadlineMs = 45000;   // the whole fetch, the wait for the link included

enum class FetchPhase : uint8_t { Idle, Running, Done };
enum class FetchOutcome : uint8_t { None, Ok, Network, SdCard, Cancelled, Timeout };

// The worker reads s_fetchCancel and writes the outcome, then the phase (last); the main task owns the rest.
std::atomic<uint8_t> s_fetchPhase{static_cast<uint8_t>(FetchPhase::Idle)};
std::atomic<uint8_t> s_fetchOutcome{static_cast<uint8_t>(FetchOutcome::None)};
std::atomic<bool> s_fetchCancel{false};
uint32_t s_fetchTicket = 0;
uint32_t s_fetchNextTicket = 1;
uint32_t s_fetchStartMs = 0;

FetchPhase fetchPhase() { return static_cast<FetchPhase>(s_fetchPhase.load()); }

const char* outcomeName(const FetchOutcome outcome) {
  switch (outcome) {
    case FetchOutcome::Ok:
      return "ok";
    case FetchOutcome::Network:
      return "network";
    case FetchOutcome::SdCard:
      return "sd";
    case FetchOutcome::Cancelled:
      return "cancelled";
    case FetchOutcome::Timeout:
      return "timeout";
    case FetchOutcome::None:
      break;
  }
  return "none";
}

bool tlsFloorOk() {
#if defined(BOBO_PLATFORM_SIFLI) && BOBO_PLATFORM_SIFLI
  // SiFli: mbedTLS takes all its memory from PSRAM (bobo-sifli app/net/tls_sifli.cpp), so the floor is PSRAM's.
  if (bobo::sys::free_psram() < bobo::net::Downloader::MIN_TLS_FREE_HEAP ||
      bobo::sys::max_alloc_psram() < bobo::net::Downloader::MIN_TLS_MAX_ALLOC) {
    LOG_ERR("FONT", "Low PSRAM for the manifest (%u free, %u max block)", bobo::sys::free_psram(),
            bobo::sys::max_alloc_psram());
    return false;
  }
#else
  if (bobo::sys::free_heap() < bobo::net::Downloader::MIN_TLS_FREE_HEAP ||
      bobo::sys::max_alloc_heap() < bobo::net::Downloader::MIN_TLS_MAX_ALLOC) {
    LOG_ERR("FONT", "Low heap for the manifest (%u free, %u max block)", bobo::sys::free_heap(), bobo::sys::max_alloc_heap());
    return false;
  }
#endif
  return true;
}

// Downloads fonts.json to kManifestTmp (via a .part file). Touches no page and no font cache: a page may leave
// while it runs. Every wait is bounded: the link wait, each socket operation, and the whole fetch (the abort
// callback, which the TLS handshake and every read loop poll, also fires at the deadline).
void fetchWorker(void*) {
  const uint32_t t0 = bobo::time::millis();
  const auto expired = [t0] { return bobo::time::millis() - t0 >= kFetchDeadlineMs; };
  FetchOutcome outcome = FetchOutcome::Network;
  int status = 0;
  size_t bytes = 0;
  const std::string part = std::string(kManifestTmp) + ".part";
  {
    bobo::net::Lease wifi(true, true);  // the user opened the page
    if (!wifi.wait(kLinkWaitMs, &s_fetchCancel)) {
      outcome = s_fetchCancel.load() ? FetchOutcome::Cancelled : FetchOutcome::Network;
    } else {
      bobo::storage::remove(part.c_str());
      bobo::storage::File file;
      if (!bobo::storage::openFileForWrite("FONT", part.c_str(), file)) {
        outcome = FetchOutcome::SdCard;
      } else {
        bool writeFailed = false;
        bobo::net::FetchSink sink;
        sink.write = [&](const uint8_t* data, const size_t len) {
          if (file.write(data, len) == len) return true;
          writeFailed = true;
          return false;
        };
        // The server ignored a Range request and restarts the body: reopening for write truncates.
        sink.rewind = [&] {
          file.close();
          return bobo::storage::openFileForWrite("FONT", part.c_str(), file);
        };
        bobo::net::FetchResult result;
        {
          bobo::net::Transfer transfer;
          bobo::net::FetchOptions options;
          result = bobo::net::fetch(
              fontsource::manifest, options,
              [](bobo::net::HttpClient& http, bool) {
                http.setTimeout(kFetchOpTimeoutMs);
                http.setCABundle();
                http.setUserAgent("BoBo-ESP32-" CROSSPOINT_VERSION);
              },
              sink, [&expired] { return s_fetchCancel.load() || expired(); });
        }
        if (file.isOpen()) file.close();
        status = result.status;
        bytes = result.bytes;
        if (result.aborted) {
          outcome = s_fetchCancel.load() ? FetchOutcome::Cancelled : FetchOutcome::Timeout;
        } else if (writeFailed || result.stopped) {
          outcome = FetchOutcome::SdCard;
        } else if (result.status < 200 || result.status >= 300 || !result.complete || result.bytes == 0) {
          outcome = expired() ? FetchOutcome::Timeout : FetchOutcome::Network;
        } else if (!bobo::storage::replaceFile(part.c_str(), kManifestTmp)) {
          outcome = FetchOutcome::SdCard;
        } else {
          outcome = FetchOutcome::Ok;
        }
      }
      if (outcome != FetchOutcome::Ok) bobo::storage::remove(part.c_str());
    }
  }
  LOG_INF("FONTDL", "list fetch: state=done elapsed_ms=%u result=%s status=%d bytes=%u",
          static_cast<unsigned>(bobo::time::millis() - t0), outcomeName(outcome), status,
          static_cast<unsigned>(bytes));
  s_fetchOutcome.store(static_cast<uint8_t>(outcome));
  s_fetchPhase.store(static_cast<uint8_t>(FetchPhase::Done));  // last: the main task may start the next one now
  bobo::os::task_exit();
}

// A fetch nobody will collect (its page left): drop what it left behind.
void dropUncollected() {
  if (fetchPhase() != FetchPhase::Done) return;
  bobo::storage::remove(kManifestTmp);
  s_fetchPhase.store(static_cast<uint8_t>(FetchPhase::Idle));
}

int hexDigit(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// "1.2.3-foo" -> {1, 2, 3}; missing parts are 0.
void parseVersion(const char* text, int out[3]) {
  out[0] = out[1] = out[2] = 0;
  if (!text) return;
  for (int i = 0; i < 3 && *text; ++i) {
    if (*text < '0' || *text > '9') return;
    char* end = nullptr;
    out[i] = static_cast<int>(strtol(text, &end, 10));
    text = end;
    if (*text != '.') return;
    ++text;
  }
}

uint16_t permille(const JsonVariantConst value) {
  if (!value.is<float>() && !value.is<int>()) return 0;
  const float percent = value.as<float>();
  return static_cast<uint16_t>(std::clamp(percent * 10.0f + 0.5f, 0.0f, 1000.0f));
}
}  // namespace

bool parseSha256Hex(const char* hex, uint8_t out[32]) {
  if (!hex || strlen(hex) != 64) return false;
  for (int i = 0; i < 32; ++i) {
    const int hi = hexDigit(hex[2 * i]);
    const int lo = hexDigit(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  return true;
}

void formatSha256Hex(const uint8_t sha[32], char out[65]) {
  static const char kHex[] = "0123456789abcdef";
  for (int i = 0; i < 32; ++i) {
    out[2 * i] = kHex[sha[i] >> 4];
    out[2 * i + 1] = kHex[sha[i] & 0xF];
  }
  out[64] = '\0';
}

bool firmwareAtLeast(const char* required) {
  if (!required || !*required) return true;
  int have[3];
  int need[3];
  parseVersion(BOBO_FIRMWARE_VERSION, have);
  parseVersion(required, need);
  for (int i = 0; i < 3; ++i) {
    if (have[i] != need[i]) return have[i] > need[i];
  }
  return true;
}

void FontCatalog::clear() { std::vector<FontCatalogEntry>().swap(entries); }

const FontCatalogEntry* FontCatalog::systemEntry() const {
  for (const auto& entry : entries) {
    if (entry.system) return &entry;
  }
  return nullptr;
}

bool FontCatalog::load(GfxRenderer& renderer, std::string& error) {
  clear();
  // The same worker as the library page; this caller (the system-font setup) waits for it on its own task, which
  // is bounded: the fetch's deadline plus at most one socket operation.
  const uint32_t t0 = bobo::time::millis();
  uint32_t ticket = 0;
  while ((ticket = startFetch(renderer, error)) == 0) {
    if (!error.empty()) return false;
    if (bobo::time::millis() - t0 >= static_cast<uint32_t>(kFetchOpTimeoutMs) + 5000) {  // a cancelled one is stuck
      error = tr(STR_FONT3_ERR_NETWORK);
      return false;
    }
    bobo::time::delay(50);
  }
  for (;;) {
    const Fetch state = pollFetch(ticket, error);
    if (state != Fetch::Running) return state == Fetch::Loaded;
    bobo::time::delay(50);
  }
}

uint32_t FontCatalog::startFetch(GfxRenderer& renderer, std::string& error) {
  if (!fontsource::enabled()) {
    error = tr(STR_DISABLED);
    return 0;  // do not touch caches, the SD card, the radio or the worker
  }
  error.clear();
  dropUncollected();
  if (fetchPhase() != FetchPhase::Idle) return 0;  // a cancelled fetch is still stopping
  // The manifest is downloaded to a temp file: TLS buffers and the JSON never
  // sit in RAM together. The caches belong to this (main) task.
  if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
  if (!tlsFloorOk()) {
    error = tr(STR_FONT3_ERR_MEMORY);
    return 0;
  }
  bobo::storage::remove(kManifestTmp);
  s_fetchCancel.store(false);
  s_fetchOutcome.store(static_cast<uint8_t>(FetchOutcome::None));
  s_fetchPhase.store(static_cast<uint8_t>(FetchPhase::Running));
  s_fetchTicket = s_fetchNextTicket++;
  if (s_fetchNextTicket == 0) s_fetchNextTicket = 1;
  s_fetchStartMs = bobo::time::millis();
  if (!bobo::os::spawn({"fontlist", kFetchStack, 1, bobo::os::Core::Background}, fetchWorker, nullptr)) {
    LOG_ERR("FONTDL", "list fetch: state=failed elapsed_ms=0 result=no_task (stack/TCB allocation)");
    s_fetchPhase.store(static_cast<uint8_t>(FetchPhase::Idle));
    s_fetchTicket = 0;
    error = tr(STR_FONT3_ERR_MEMORY);
    return 0;
  }
  LOG_INF("FONTDL", "list fetch: state=start ticket=%u deadline_ms=%u op_timeout_ms=%d",
          static_cast<unsigned>(s_fetchTicket), static_cast<unsigned>(kFetchDeadlineMs), kFetchOpTimeoutMs);
  return s_fetchTicket;
}

FontCatalog::Fetch FontCatalog::pollFetch(const uint32_t ticket, std::string& error) {
  if (ticket == 0 || ticket != s_fetchTicket) {
    error = tr(STR_FONT3_ERR_NETWORK);
    return Fetch::Failed;
  }
  if (fetchPhase() != FetchPhase::Done) return Fetch::Running;
  const auto outcome = static_cast<FetchOutcome>(s_fetchOutcome.load());
  s_fetchTicket = 0;
  s_fetchPhase.store(static_cast<uint8_t>(FetchPhase::Idle));
  bool ok = false;
  if (outcome == FetchOutcome::Ok) {
    clear();
    ok = parse(kManifestTmp, error);
  } else {
    error = outcome == FetchOutcome::SdCard ? tr(STR_FONT3_ERR_SD) : tr(STR_FONT3_ERR_NETWORK);
    LOG_ERR("FONT", "Failed to fetch manifest from %s (%s)", fontsource::manifest, outcomeName(outcome));
  }
  bobo::storage::remove(kManifestTmp);
  LOG_INF("FONTDL", "list fetch: state=collected elapsed_ms=%u result=%s families=%u",
          static_cast<unsigned>(bobo::time::millis() - s_fetchStartMs), ok ? "loaded" : outcomeName(outcome),
          static_cast<unsigned>(entries.size()));
  return ok ? Fetch::Loaded : Fetch::Failed;
}

void FontCatalog::cancelFetch(const uint32_t ticket, const uint32_t waitMs) {
  if (ticket == 0 || ticket != s_fetchTicket) return;
  s_fetchCancel.store(true);
  s_fetchTicket = 0;  // nobody collects it now; the next startFetch() drops what it leaves
  const uint32_t t0 = bobo::time::millis();
  while (fetchPhase() == FetchPhase::Running && bobo::time::millis() - t0 < waitMs) bobo::time::delay(20);
  const bool stopped = fetchPhase() != FetchPhase::Running;
  dropUncollected();
  LOG_INF("FONTDL", "list fetch: state=cancel elapsed_ms=%u result=%s", static_cast<unsigned>(bobo::time::millis() - s_fetchStartMs),
          stopped ? "stopped" : "stopping");
}

bool FontCatalog::parse(const char* path, std::string& error) {
  bobo::storage::File file;
  if (!bobo::storage::openFileForRead("FONT", path, file)) {
    error = tr(STR_FONT3_ERR_SD);
    return false;
  }
  JsonDocument doc;
  DeserializationError err;
  {
    // Only the keys the device reads, to keep the DOM small.
    JsonDocument filter;
    filter["version"] = true;
    filter["baseUrl"] = true;
    JsonObject f = filter["families"][0].to<JsonObject>();
    for (const char* key : {"name", "displayName", "summary", "styles", "coverage", "license", "licenseUrl",
                            "recommended", "system", "minFirmware", "owner"}) {
      f[key] = true;
    }
    f["hanzi"]["count"] = true;
    f["hanzi"]["gb2312"] = true;
    f["hanzi"]["tongyong"] = true;
    JsonObject fileKeys = f["files"][0].to<JsonObject>();
    for (const char* key : {"name", "size", "sha256"}) fileKeys[key] = true;
    err = deserializeJson(doc, file, DeserializationOption::Filter(filter));
  }
  file.close();
  if (err) {
    LOG_ERR("FONT", "Manifest parse error: %s", err.c_str());
    error = err == DeserializationError::NoMemory ? tr(STR_FONT3_ERR_MEMORY) : tr(STR_INVALID_FONT_MANIFEST);
    return false;
  }
  const int version = doc["version"] | 0;
  if (version != kManifestVersion) {
    LOG_ERR("FONT", "Unsupported manifest version: %d", version);
    error = tr(STR_INVALID_FONT_MANIFEST);
    return false;
  }
  const char* baseUrl = doc["baseUrl"] | "";
  if (!fontsource::usableBase(baseUrl) && doc["families"].size() > 0) {
    error = tr(STR_INVALID_FONT_MANIFEST);
    return false;
  }

  JsonArrayConst families = doc["families"].as<JsonArrayConst>();
  entries.reserve(families.size());
  for (JsonObjectConst fObj : families) {
    FontCatalogEntry entry;
    entry.family = fObj["name"] | "";
    if (!FontInstaller::isValidFamilyName(entry.family.c_str())) {
      LOG_ERR("FONT", "Skipping family with an invalid name: %s", entry.family.c_str());
      continue;
    }
    const char* minFirmware = fObj["minFirmware"] | "";
    if (!firmwareAtLeast(minFirmware)) {
      LOG_INF("FONT", "%s needs firmware %s", entry.family.c_str(), minFirmware);
      continue;
    }
    entry.displayName = fObj["displayName"] | "";
    entry.description = fObj["summary"] | "";
    entry.license = fObj["license"] | "";
    const char* licenseUrl = fObj["licenseUrl"] | "";
    if (cloudlinks::absoluteHttps(licenseUrl)) entry.licenseUrl = licenseUrl;
    entry.baseUrl = baseUrl;
    entry.recommended = static_cast<uint16_t>(std::clamp(fObj["recommended"] | 0, 0, 0xFFFF));
    entry.system = fObj["system"] | false;
    if (fObj["hanzi"].is<JsonObjectConst>()) {
      JsonObjectConst hanzi = fObj["hanzi"].as<JsonObjectConst>();
      entry.hanzi = hanzi["count"] | 0u;
      entry.gb2312Permille = permille(hanzi["gb2312"]);
      entry.tongyongPermille = permille(hanzi["tongyong"]);
      entry.hanziKnown = true;
    }
    // "cjk" / "latin": from the font's cmap (the cloud falls back to the admin's scripts).
    entry.cjk = strcmp(fObj["coverage"] | "cjk", "cjk") == 0;

    for (JsonObjectConst fileObj : fObj["files"].as<JsonArrayConst>()) {
      FontCatalogFile fileEntry;
      fileEntry.name = fileObj["name"] | "";
      fileEntry.size = fileObj["size"] | 0u;
      // Every file is checked against its SHA-256: an entry without one is malformed.
      if (!parseSha256Hex(fileObj["sha256"] | "", fileEntry.sha256)) {
        LOG_ERR("FONT", "Malformed manifest file entry: no sha256 for %s", fileEntry.name.c_str());
        error = tr(STR_INVALID_FONT_MANIFEST);
        clear();
        return false;
      }
      entry.totalSize += fileEntry.size;
      entry.files.push_back(std::move(fileEntry));
    }
    if (entry.files.empty()) continue;
    const size_t styles = fObj["styles"].as<JsonArrayConst>().size();
    entry.styleCount = static_cast<uint8_t>(std::clamp<size_t>(styles ? styles : entry.files.size(), 1, 4));
    entries.push_back(std::move(entry));
  }
  LOG_INF("FONT", "Manifest loaded: %u families", static_cast<unsigned>(entries.size()));
  return true;
}

void FontCatalog::refreshInstalled(const FontInstaller& installer) {
  for (auto& entry : entries) refreshInstalled(entry, installer);
}

void FontCatalog::refreshInstalled(FontCatalogEntry& entry, const FontInstaller& installer) {
  entry.installed = installer.isFamilyInstalled(entry.family.c_str());
  entry.hasUpdate = false;
  if (!entry.installed) return;
  char dir[160];
  FontInstaller::buildFamilyDir(entry.family.c_str(), dir, sizeof(dir));
  // A file the manifest names but the card lacks (e.g. a family whose .otf was
  // replaced by .ttf), another size, or a receipt that does not vouch for this
  // very file marks an update.
  for (const auto& file : entry.files) {
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, file.name.c_str());
    bobo::storage::File f;
    if (!bobo::storage::exists(path) || !bobo::storage::openFileForRead("FONT", path, f) || f.fileSize() != file.size) {
      entry.hasUpdate = true;
      return;
    }
    f.close();
    uint8_t installed[32];
    if (!FontInstaller::readReceipt(dir, file.name.c_str(), installed) ||
        memcmp(installed, file.sha256, sizeof(installed)) != 0) {
      entry.hasUpdate = true;
      return;
    }
  }
}
