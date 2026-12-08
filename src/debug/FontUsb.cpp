#include "FontUsb.h"

#include <BoardConfig.h>
#include <CryptoPsa.h>
#include <Logging.h>
#include <Memory.h>
#include <SdCardFontRegistry.h>
#include <bobo/mem.h>
#include <bobo/storage.h>
#include <bobo/time.h>
#include <strings.h>  // strcasecmp

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "FontInstaller.h"
#include "FontUsbLogic.h"
#include "SdCardFontSystem.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/settings/UsbFontImportActivity.h"
#include "fonts/FontDownloadJob.h"
#include "fonts/FontDownloadTask.h"
#include "fonts/SystemFont.h"
#include "network/BoBoCloud.h"
#include "setup/WebSetupService.h"

#if defined(ARDUINO_ARCH_ESP32)
#include <soc/soc_caps.h>
#endif
// logSerial is HWCDC, the USB Serial/JTAG port (Logging.h): its receive queue can be resized.
#if defined(ARDUINO_ARCH_ESP32) && SOC_USB_SERIAL_JTAG_SUPPORTED && ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
#define FONTUSB_HWCDC 1
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wvolatile"
#include <hal/usb_serial_jtag_ll.h>
#pragma GCC diagnostic pop
#else
#define FONTUSB_HWCDC 0
#endif

namespace fontusb {
namespace {

constexpr const char* kTag = "FONTUSB";

enum class Mode : uint8_t { Replace, Add };
enum class End : uint8_t { Committed, Aborted, Cancelled, Expired };

// A file that arrived whole and matched its sha256.
struct Received {
  std::string name;
  uint32_t size = 0;
  uint8_t sha[32] = {};
};

// The file being received.
struct Incoming {
  bool open = false;
  std::string name;
  std::string path;  // in the staging (replace) or upload (add) folder
  uint8_t expected[32] = {};
  logic::FileProgress progress;
  bool font = false;     // not LICENSE.txt: its first bytes must be a TrueType or .cpfont header
  uint8_t head[8] = {};  // the first bytes, collected across chunks
  bobo::storage::File out;
  std::unique_ptr<crypto::Sha256> hash;
};

struct Session {
  bool open = false;
  uint32_t id = 0;  // the `s` of the requests
  std::string family;
  std::string label;  // display_name ("": keep the installed family's)
  Mode mode = Mode::Replace;
  size_t chunkMax = 0;
  std::unique_ptr<uint8_t[]> chunk;  // the payload of one font.data (PSRAM)
  Incoming file;
  std::vector<Received> files;
  uint32_t doneBytes = 0;  // of `files`
  uint32_t total = 0;      // font.begin's `total` (0: not given)
  uint32_t touched = 0;
  bool cancelRequested = false;  // Back on the progress screen: ended by the next request or loop()
};

Session session;
uint32_t lastId = 0;
uint32_t cancelledId = 0;  // the last session cancelled on the device: its requests get `cancelled`
bool rxEnlarged = false;

bool fail(JsonObject error, const char* code, const char* fmt, ...) {
  char msg[200];
  va_list args;
  va_start(args, fmt);
  vsnprintf(msg, sizeof(msg), fmt, args);
  va_end(args);
  error["code"] = code;
  error["msg"] = msg;
  return false;
}

// --- USB receive buffer --------------------------------------------------------------------------

// HWCDC's receive interrupt empties the 64-byte USB FIFO into a byte queue (256 bytes from
// Serial.begin()) and drops whatever does not fit, so a chunk sent in one go would lose bytes whenever
// the main loop is elsewhere. A session sizes the queue for a request line plus a whole chunk
// (logic::rxBytesFor), then puts the default back.
bool resizeUsbRx(const size_t bytes) {
#if FONTUSB_HWCDC
  // The queue is swapped with the receive interrupt off: a packet waits in the USB FIFO (the host is
  // held off meanwhile), and the interrupt never writes to a queue being freed. The tick lets an
  // interrupt already running on the other core finish.
  static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  portENTER_CRITICAL(&mux);
  usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
  portEXIT_CRITICAL(&mux);
  bobo::time::delay(1);
  const bool ok = logSerial.setRxBufferSize(bytes) == bytes;
  if (!ok && logSerial.setRxBufferSize(logic::kDefaultRxBytes) != logic::kDefaultRxBytes) {
    LOG_ERR(kTag, "USB receive queue lost");
  }
  portENTER_CRITICAL(&mux);
  usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
  // Another task's log write may have switched the send interrupt on while the mask register was being
  // changed (a read-modify-write HWCDC guards with its own lock): switch it on again so no log line
  // waits. HWCDC's interrupt switches it off by itself when there is nothing to send.
  usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
  portEXIT_CRITICAL(&mux);
  return ok;
#else
  (void)bytes;
  return false;
#endif
}

// The chunk size a new session offers: `chunk`, with the receive queue grown to match, else the
// smallest one, which travels with the default queue.
size_t prepareRx(const size_t chunk) {
  if (!logic::needsLargerRx(chunk)) return chunk;
  if (!resizeUsbRx(logic::rxBytesFor(chunk))) {
    LOG_ERR(kTag, "No room for a %u-byte USB queue: %u-byte chunks", static_cast<unsigned>(logic::rxBytesFor(chunk)),
            static_cast<unsigned>(logic::kSmallestChunk));
    return logic::kSmallestChunk;
  }
  rxEnlarged = true;
  return chunk;
}

void restoreRx() {
  if (!rxEnlarged) return;
  resizeUsbRx(logic::kDefaultRxBytes);
  rxEnlarged = false;
}

// The payload after a font.data line: as many of `len` bytes as arrive before `deadline`.
size_t readPayload(uint8_t* into, const size_t len, const uint32_t deadline) {
  size_t got = 0;
  while (got < len) {
    const int ready = logSerial.available();
    if (ready > 0) {
      const size_t n = logSerial.read(into + got, std::min(static_cast<size_t>(ready), len - got));
      if (n == 0 || n > len - got) break;  // HWCDC::read() answers (size_t)-1 without a queue
      got += n;
      continue;
    }
    if (static_cast<int32_t>(bobo::time::millis() - deadline) >= 0) break;
    bobo::time::delay(1);
  }
  return got;
}

// A payload nothing can use is still read, so that the next request line starts clean.
size_t discardPayload(const size_t len, const uint32_t deadline) {
  uint8_t scratch[128];
  size_t got = 0;
  while (got < len) {
    const size_t want = std::min(sizeof(scratch), len - got);
    const size_t n = readPayload(scratch, want, deadline);
    got += n;
    if (n < want) break;
  }
  return got;
}

// --- Session -------------------------------------------------------------------------------------

void copyUtf8(char* out, const size_t cap, const std::string& text) {
  size_t len = std::min(text.size(), cap - 1);
  while (len > 0 && len < text.size() && (static_cast<uint8_t>(text[len]) & 0xC0) == 0x80) --len;
  memcpy(out, text.data(), len);
  out[len] = '\0';
}

std::string stagingDir() {
  char dir[192];
  if (session.mode == Mode::Add) {
    FontInstaller::buildUploadPath(session.family.c_str(), "", dir, sizeof(dir));
  } else {
    FontInstaller::buildStagingPath(session.family.c_str(), "", dir, sizeof(dir));
  }
  std::string out = dir;
  if (!out.empty() && out.back() == '/') out.pop_back();
  return out;
}

// The unfinished file goes: its handle closed, its bytes removed.
void dropFile() {
  Incoming& f = session.file;
  if (!f.open) return;
  f.out.close();
  if (!f.path.empty() && bobo::storage::exists(f.path.c_str())) bobo::storage::remove(f.path.c_str());
  f = Incoming{};
}

// A checked file of that name is about to be sent again.
void forget(const char* name) {
  auto& files = session.files;
  for (auto it = files.begin(); it != files.end(); ++it) {
    if (it->name != name) continue;
    session.doneBytes -= it->size;
    files.erase(it);
    return;
  }
}

void endSession(const End how) {
  if (!session.open) return;
  static constexpr const char* kHow[] = {"committed", "aborted", "cancelled on the device", "expired"};
  LOG_INF(kTag, "Session %u (%s): %s", static_cast<unsigned>(session.id), session.family.c_str(),
          kHow[static_cast<uint8_t>(how)]);
  dropFile();
  if (how != End::Committed) {
    FontInstaller installer(sdFontSystem.registry());
    if (session.mode == Mode::Add) {
      installer.abortUpload(session.family.c_str());
    } else {
      installer.abortStaging(session.family.c_str());
    }
  }
  if (how == End::Cancelled) cancelledId = session.id;
  session = Session{};
  restoreRx();
}

// The open session named by `s`, touched; else the error the host gets.
bool sessionFor(JsonObjectConst args, JsonObject error) {
  if (session.cancelRequested) endSession(End::Cancelled);
  const uint32_t s = args["s"] | 0u;
  if (session.open && s == session.id) {
    session.touched = bobo::time::millis();
    return true;
  }
  if (s != 0 && s == cancelledId) return fail(error, "cancelled", "the import was cancelled on the device");
  return fail(error, "no_session", "no open session %u (font.begin starts one)", static_cast<unsigned>(s));
}

const char* busyReason() {
  if (session.open) return "session";
  if (fontdl::busy()) return "download";
  if (WebSetupService::busy()) return "setup";
  return nullptr;
}

bool refuseBusy(JsonObject error) {
  const char* why = busyReason();
  if (!why) return false;
  fail(error, "busy", "busy: %s", why);
  error["reason"] = why;
  return true;
}

// A folder name the installer takes, and not the firmware's built-in family.
bool validFamily(const char* family) {
  return FontInstaller::isValidFamilyName(family) && strcmp(family, SdCardFontSystem::SYSTEM_UI_FAMILY) != 0;
}

bool validLabel(const char* label) {
  if (strlen(label) > 255) return false;
  for (const char* p = label; *p; ++p) {
    if (static_cast<uint8_t>(*p) < 0x20 || *p == 0x7F) return false;
  }
  return true;
}

bool endsWith(const std::string& text, const char* suffix) {
  const size_t n = strlen(suffix);
  return text.size() >= n && strcasecmp(text.c_str() + text.size() - n, suffix) == 0;
}

// The first bytes of a font file: TrueType for .ttf/.otf, the .cpfont header for .cpfont.
bool headOk(const Incoming& f) {
  const auto format = FontInstaller::sniffFormat(f.head, sizeof(f.head));
  return endsWith(f.name, ".cpfont") ? format == FontInstaller::FontFormat::CpFont
                                     : format == FontInstaller::FontFormat::TrueType;
}

// --- Replies -------------------------------------------------------------------------------------

const char* stateName(const sysfont::State state) {
  switch (state) {
    case sysfont::State::Ok:
      return "ok";
    case sysfont::State::Unverified:
      return "unverified";
    case sysfont::State::NoCard:
      return "no_card";
    case sysfont::State::Missing:
      return "missing";
    case sysfont::State::Corrupt:
      return "corrupt";
    case sysfont::State::NotRequired:
      break;
  }
  return "not_required";
}

void describeSysfont(JsonObject out) {
  out["state"] = stateName(sysfont::cachedState());
  out["family"] = sysfont::family();
  out["full_family"] = sysfont::fullFamily();
}

// Font files and LICENSE.txt of a family folder, with their receipt hashes (null without one).
void listFiles(const char* dir, JsonArray files) {
  bobo::storage::File folder = bobo::storage::open(dir);
  if (!folder || !folder.isDirectory()) return;
  char name[128];
  int count = 0;
  for (bobo::storage::File entry = folder.openNextFile(); entry && count < 64; entry = folder.openNextFile()) {
    if (entry.isDirectory() || !entry.getName(name, sizeof(name))) continue;
    if (!logic::isLicense(name) && !FontInstaller::isValidFontFilename(name)) continue;
    JsonObject item = files.add<JsonObject>();
    item["name"] = name;
    item["size"] = static_cast<uint32_t>(entry.fileSize());
    uint8_t sha[32];
    if (FontInstaller::readReceipt(dir, name, sha)) {
      char hex[65];
      logic::sha256ToHex(sha, hex);
      item["sha256"] = hex;
    } else {
      item["sha256"] = nullptr;
    }
    ++count;
  }
}

void describeFamily(const std::string& name, const std::string& displayName, const std::string& standard,
                    const std::string& full, JsonObject out) {
  out["family"] = name;
  if (displayName.empty()) {
    out["display_name"] = nullptr;
  } else {
    out["display_name"] = displayName;
  }
  if (name == standard) {
    out["system"] = "standard";
  } else if (name == full) {
    out["system"] = "full";
  } else {
    out["system"] = nullptr;
  }
  char dir[160];
  FontInstaller::buildFamilyDir(name.c_str(), dir, sizeof(dir));
  listFiles(dir, out["files"].to<JsonArray>());
  out["reader"] = name == SETTINGS.sdFontFamilyName;
}

void describeInstalled(const std::string& family, JsonObject out) {
  const SdCardFontFamilyInfo* info = sdFontSystem.registry().findFamily(family);
  describeFamily(family, info ? info->displayName : std::string(), sysfont::family(), sysfont::fullFamily(), out);
}

void describeReceived(const Received& file, JsonObject out) {
  char hex[65];
  logic::sha256ToHex(file.sha, hex);
  out["name"] = file.name;
  out["size"] = file.size;
  out["sha256"] = hex;
}

// --- Installing ----------------------------------------------------------------------------------

// add: LICENSE.txt is no font file (commitUpload takes only those): moved into the family here.
bool moveLicense(const Received& file) {
  FontInstaller installer(sdFontSystem.registry());
  const char* family = session.family.c_str();
  if (!installer.ensureFamilyDir(family)) return false;
  char staged[192];
  char live[192];
  char dir[160];
  FontInstaller::buildUploadPath(family, file.name.c_str(), staged, sizeof(staged));
  FontInstaller::buildFontPath(family, file.name.c_str(), live, sizeof(live));
  FontInstaller::buildFamilyDir(family, dir, sizeof(dir));
  return bobo::storage::replaceFile(staged, live) && FontInstaller::setReceipt(dir, file.name.c_str(), file.sha);
}

// A system-font edition whose required files (the Regular) are exactly its known spec's: the gate lifts
// and onboarding's font step is done. Anything else only refreshes the cached state.
void noteSystemFont(const std::string& family, const std::vector<Received>& files) {
  if (!sysfont::isEditionFamily(family)) return;
  const sysfont::Edition edition = family == sysfont::family() ? sysfont::Edition::Standard : sysfont::Edition::Full;
  sysfont::Spec spec;
  bool matches = sysfont::loadEdition(edition, spec);
  bool required = false;
  for (const auto& wanted : spec.files) {
    if (!sysfont::requiredFile(wanted.name)) continue;
    required = true;
    const auto it =
        std::find_if(files.begin(), files.end(), [&wanted](const Received& got) { return got.name == wanted.name; });
    if (it == files.end() || it->size != wanted.size || memcmp(it->sha, wanted.sha256, sizeof(it->sha)) != 0) {
      matches = false;
    }
  }
  if (matches && required) {
    LOG_INF(kTag, "System font %s imported and verified", family.c_str());
    sysfont::noteVerified(family);
    fontdl::kick();  // its other styles follow in the background, as after a download
  } else {
    sysfont::check(false);
  }
}

bool systemFontRequired(const char* family) {
  if (!sysfont::isEditionFamily(family)) return false;
  sysfont::Spec spec;
  if (!sysfont::loadSpec(spec)) return false;  // no system font is required
  const bool full = family != sysfont::family();
  const auto self = full ? sysfont::Edition::Full : sysfont::Edition::Standard;
  const auto other = full ? sysfont::Edition::Standard : sysfont::Edition::Full;
  return sysfont::checkEdition(self, false) == sysfont::State::Ok &&
         sysfont::checkEdition(other, false) != sysfont::State::Ok;
}

void showScreen(GfxRenderer& renderer, MappedInputManager& input) {
  auto screen = makeUniqueNoThrow<UsbFontImportActivity>(renderer, input, session.id);
  if (!screen) {
    LOG_ERR(kTag, "OOM: progress screen");
    return;
  }
  activityManager.pushActivity(std::move(screen));
}

}  // namespace

// --- Commands ------------------------------------------------------------------------------------

bool cmdInfo(GfxRenderer&, MappedInputManager&, JsonObjectConst, JsonObject out, JsonObject) {
  if (session.cancelRequested) endSession(End::Cancelled);
  out["font_protocol"] = kVersion;
  out["version"] = CROSSPOINT_VERSION;
  out["build"] = bobocloud::firmwareBuild();
  out["board"] = BoardConfig::ACTIVE.name;
  const bool ready = bobo::storage::ready();
  JsonObject card = out["card"].to<JsonObject>();
  card["ready"] = ready;
  if (ready) {
    card["free_bytes"] = bobo::storage::freeBytes();
    card["total_bytes"] = static_cast<uint64_t>(bobo::storage::cardSectors()) * 512;
  }
  out["root"] = SdCardFontRegistry::defaultWriteRoot();
  JsonArray families = out["families"].to<JsonArray>();
  if (ready) {
    sdFontSystem.refreshIfDirty();
    const std::string standard = sysfont::family();
    const std::string full = sysfont::fullFamily();
    for (const auto& family : sdFontSystem.registry().getFamilies()) {
      if (family.builtin) continue;
      describeFamily(family.name, family.displayName, standard, full, families.add<JsonObject>());
    }
  }
  describeSysfont(out["sysfont"].to<JsonObject>());
  if (const char* why = busyReason()) {
    out["busy"] = why;
  } else {
    out["busy"] = nullptr;
  }
  return true;
}

bool cmdBegin(GfxRenderer& renderer, MappedInputManager& input, JsonObjectConst args, JsonObject out,
              JsonObject error) {
  if (session.cancelRequested) endSession(End::Cancelled);
  if (!bobo::storage::ready()) return fail(error, "no_card", "no SD card");
  const char* family = args["family"] | "";
  const char* mode = args["mode"] | "replace";
  const char* label = args["display_name"] | "";
  if (!validFamily(family)) return fail(error, "bad_name", "family \"%s\" is not a valid font folder name", family);
  const bool add = strcmp(mode, "add") == 0;
  if (!add && strcmp(mode, "replace") != 0) return fail(error, "bad_args", "mode: replace or add");
  if (!validLabel(label)) return fail(error, "bad_name", "display_name: at most 255 bytes, no control characters");
  if (refuseBusy(error)) return false;

  // The receive queue is internal RAM (FreeRTOS allocates it there); the chunk buffer goes to PSRAM.
  const size_t want = logic::pickChunkMax(bobo::mem::largest_free_block(bobo::mem::Internal | bobo::mem::Byte));
  auto chunk = makeUniqueNoThrow<uint8_t[]>(want);
  if (!chunk) return fail(error, "no_memory", "no memory for a %u-byte chunk", static_cast<unsigned>(want));
  FontInstaller installer(sdFontSystem.registry());
  if (!(add ? installer.beginUpload(family) : installer.beginStaging(family))) {
    return fail(error, "sd_write", "cannot create the staging folder for %s", family);
  }
  const size_t chunkMax = prepareRx(want);

  uint32_t id = bobo::time::millis();
  if (id <= lastId) id = lastId + 1;
  lastId = id;
  cancelledId = 0;
  session.open = true;
  session.id = id;
  session.family = family;
  session.label = label;
  session.mode = add ? Mode::Add : Mode::Replace;
  session.chunkMax = chunkMax;
  session.chunk = std::move(chunk);
  session.total = args["total"] | 0u;
  session.touched = bobo::time::millis();
  LOG_INF(kTag, "Session %u: %s %s, %u-byte chunks", static_cast<unsigned>(id), add ? "add to" : "replace", family,
          static_cast<unsigned>(chunkMax));
  showScreen(renderer, input);

  out["s"] = id;
  out["chunk_max"] = chunkMax;
  out["free_bytes"] = bobo::storage::freeBytes();
  return true;
}

bool cmdOpen(GfxRenderer&, MappedInputManager&, JsonObjectConst args, JsonObject out, JsonObject error) {
  if (!sessionFor(args, error)) return false;
  const char* name = args["name"] | "";
  const bool license = logic::isLicense(name);
  if (!license && !FontInstaller::isValidFontFilename(name)) {
    return fail(error, "bad_name", "\"%s\": a .ttf, .otf or .cpfont name ([A-Za-z0-9_-]) or LICENSE.txt", name);
  }
  if (!args["size"].is<uint32_t>()) return fail(error, "bad_args", "size: the file's bytes");
  const uint32_t size = args["size"].as<uint32_t>();
  uint8_t sha[32];
  if (!logic::sha256FromHex(args["sha256"] | "", sha)) return fail(error, "bad_args", "sha256: 64 hex digits");
  if (size > logic::kMaxFileBytes) {
    return fail(error, "too_large", "%s: %u bytes, at most %u", name, static_cast<unsigned>(size),
                static_cast<unsigned>(logic::kMaxFileBytes));
  }
  if (!license && size < sizeof(Incoming::head)) return fail(error, "format", "%s is too small for a font", name);

  dropFile();    // an unfinished file (this one, or another) starts over
  forget(name);  // a checked copy of this name is replaced
  const uint64_t free = bobo::storage::freeBytes();
  if (!logic::roomFor(free, size)) {
    fail(error, "card_full", "%s needs %u bytes and 1 MB to spare on the card", name, static_cast<unsigned>(size));
    error["need"] = static_cast<uint64_t>(size) + logic::kCardReserve;
    error["free"] = free;
    return false;
  }
  char path[192];
  if (session.mode == Mode::Add) {
    FontInstaller::buildUploadPath(session.family.c_str(), name, path, sizeof(path));
  } else {
    FontInstaller::buildStagingPath(session.family.c_str(), name, path, sizeof(path));
  }
  Incoming& f = session.file;
  f.hash = makeUniqueNoThrow<crypto::Sha256>();
  if (!f.hash) return fail(error, "no_memory", "no memory for the hash");
  if (!bobo::storage::openFileForWrite(kTag, path, f.out)) {
    f = Incoming{};
    return fail(error, "sd_write", "cannot create %s", path);
  }
  f.open = true;
  f.name = name;
  f.path = path;
  memcpy(f.expected, sha, sizeof(sha));
  f.progress = logic::FileProgress{};
  f.progress.size = size;
  f.font = !license;
  out["s"] = session.id;
  out["name"] = name;
  return true;
}

bool cmdData(GfxRenderer&, MappedInputManager&, JsonObjectConst args, JsonObject out, JsonObject error) {
  const uint32_t deadline = bobo::time::millis() + logic::kPayloadMs;
  if (!args["len"].is<uint32_t>()) return fail(error, "bad_args", "len: the payload's bytes");
  const uint32_t len = args["len"].as<uint32_t>();
  // Larger than any chunk_max by far: not a payload this side can skip safely.
  if (len == 0 || len > 16 * logic::kChunkSizes[0]) return fail(error, "bad_args", "len: 1 to chunk_max bytes");
  // The payload is read first, whatever becomes of the request: the next request line follows it.
  const bool fits = session.open && session.chunk && len <= session.chunkMax;
  const size_t got = fits ? readPayload(session.chunk.get(), len, deadline) : discardPayload(len, deadline);
  if (!sessionFor(args, error)) return false;
  if (!fits) return fail(error, "bad_args", "len: at most chunk_max (%u)", static_cast<unsigned>(session.chunkMax));
  if (got < len) {
    fail(error, "short", "%u of %u bytes arrived: send the chunk again", static_cast<unsigned>(got),
         static_cast<unsigned>(len));
    error["got"] = static_cast<uint32_t>(got);
    return false;
  }
  Incoming& f = session.file;
  if (!f.open) return fail(error, "not_open", "no file is open (font.open)");
  if (!args["off"].is<uint32_t>() || !args["crc"].is<uint32_t>()) {
    return fail(error, "bad_args", "off and crc: unsigned integers");
  }
  const uint32_t off = args["off"].as<uint32_t>();
  const uint32_t crc = args["crc"].as<uint32_t>();
  const uint8_t* bytes = session.chunk.get();
  if (logic::crc32(0, bytes, len) != crc) {
    return fail(error, "crc", "the chunk at %u arrived damaged: send it again", static_cast<unsigned>(off));
  }
  switch (logic::classifyChunk(f.progress, off, len, crc)) {
    case logic::Chunk::Repeat:
      out["off"] = f.progress.written;
      return true;
    case logic::Chunk::Offset:
      fail(error, "offset", "%s continues at %u", f.name.c_str(), static_cast<unsigned>(f.progress.written));
      error["at"] = f.progress.written;
      return false;
    case logic::Chunk::TooLong:
      return fail(error, "bad_args", "the chunk runs past the %u bytes font.open declared",
                  static_cast<unsigned>(f.progress.size));
    case logic::Chunk::Write:
      break;
  }
  if (f.font && f.progress.written < sizeof(f.head)) {
    const size_t n = std::min<size_t>(sizeof(f.head) - f.progress.written, len);
    memcpy(f.head + f.progress.written, bytes, n);
    if (f.progress.written + n == sizeof(f.head) && !headOk(f)) {
      const std::string name = f.name;
      dropFile();
      return fail(error, "format", "%s is no TrueType font or .cpfont (CFF and collections are not supported)",
                  name.c_str());
    }
  }
  if (f.out.write(bytes, len) != len) {
    const std::string name = f.name;
    dropFile();
    const uint64_t free = bobo::storage::freeBytes();
    return fail(error, free != 0 && free < 2 * logic::kCardReserve ? "card_full" : "sd_write",
                "writing %s failed: open it again", name.c_str());
  }
  f.hash->update(bytes, len);
  logic::noteWritten(f.progress, off, len, crc);
  out["off"] = f.progress.written;
  return true;
}

bool cmdClose(GfxRenderer&, MappedInputManager&, JsonObjectConst args, JsonObject out, JsonObject error) {
  if (!sessionFor(args, error)) return false;
  Incoming& f = session.file;
  if (!f.open) {
    // The reply to the last close was lost: the same answer again.
    if (!session.files.empty()) {
      describeReceived(session.files.back(), out);
      return true;
    }
    return fail(error, "not_open", "no file is open (font.open)");
  }
  if (f.progress.written < f.progress.size) {
    fail(error, "offset", "%s has %u of %u bytes", f.name.c_str(), static_cast<unsigned>(f.progress.written),
         static_cast<unsigned>(f.progress.size));
    error["at"] = f.progress.written;
    return false;
  }
  Received file;
  file.name = f.name;
  file.size = f.progress.size;
  const bool hashed = f.hash->finish(file.sha);
  const bool closed = f.out.close();
  if (!hashed || memcmp(file.sha, f.expected, sizeof(file.sha)) != 0) {
    char hex[65];
    logic::sha256ToHex(file.sha, hex);
    dropFile();
    fail(error, "checksum", "%s does not match its sha256: open it and send it again", file.name.c_str());
    error["sha256"] = hex;
    return false;
  }
  // replace: the receipt goes with the staged folder; add: commitUpload() records it.
  if (!closed || (session.mode == Mode::Replace &&
                  !FontInstaller::setReceipt(stagingDir().c_str(), file.name.c_str(), file.sha))) {
    dropFile();
    return fail(error, "sd_write", "%s could not be saved: open it again", file.name.c_str());
  }
  f = Incoming{};  // checked: it stays in the staging folder
  session.doneBytes += file.size;
  session.files.push_back(file);
  describeReceived(file, out);
  return true;
}

bool cmdCommit(GfxRenderer& renderer, MappedInputManager&, JsonObjectConst args, JsonObject out, JsonObject error) {
  if (!sessionFor(args, error)) return false;
  if (session.file.open) {
    return fail(error, "incomplete", "%s is still open: close it first", session.file.name.c_str());
  }
  FontCatalogEntry entry;
  entry.family = session.family;
  if (session.label.empty()) {
    // replace writes name.txt anew: keep the installed family's name.
    if (const auto* installed = sdFontSystem.registry().findFamily(session.family)) {
      entry.displayName = installed->displayName;
    }
  } else {
    entry.displayName = session.label;
  }
  const Received* license = nullptr;
  for (const auto& file : session.files) {
    if (logic::isLicense(file.name.c_str())) {
      license = &file;
      continue;
    }
    FontCatalogFile item;
    item.name = file.name;
    item.size = file.size;
    memcpy(item.sha256, file.sha, sizeof(item.sha256));
    entry.totalSize += file.size;
    entry.files.push_back(std::move(item));
  }
  if (entry.files.empty()) return fail(error, "incomplete", "no font file was sent");

  const bool add = session.mode == Mode::Add;
  if (add && license && !moveLicense(*license)) {
    endSession(End::Aborted);
    return fail(error, "sd_write", "could not move LICENSE.txt into %s", entry.family.c_str());
  }
  const auto failure =
      FontDownloadJob::commit(renderer, entry, add ? FontDownloadJob::Mode::Add : FontDownloadJob::Mode::Replace);
  if (failure != FontDownloadJob::Failure::None) {
    endSession(End::Aborted);
    return fail(error, "sd_write", "installing %s failed (SD card)", entry.family.c_str());
  }
  sdFontSystem.markRegistryDirty();  // the reader reloads the family at its next ensureLoaded()
  const std::vector<Received> files = std::move(session.files);
  endSession(End::Committed);
  noteSystemFont(entry.family, files);
  describeInstalled(entry.family, out);
  describeSysfont(out["sysfont"].to<JsonObject>());
  return true;
}

bool cmdAbort(GfxRenderer&, MappedInputManager&, JsonObjectConst args, JsonObject, JsonObject) {
  if (session.cancelRequested) endSession(End::Cancelled);
  const uint32_t s = args["s"] | 0u;
  if (session.open && (s == 0 || s == session.id)) endSession(End::Aborted);
  return true;
}

bool cmdRemove(GfxRenderer& renderer, MappedInputManager&, JsonObjectConst args, JsonObject out, JsonObject error) {
  if (session.cancelRequested) endSession(End::Cancelled);
  if (!bobo::storage::ready()) return fail(error, "no_card", "no SD card");
  const char* family = args["family"] | "";
  if (!validFamily(family)) return fail(error, "bad_name", "family \"%s\" is not a valid font folder name", family);
  if (refuseBusy(error)) return false;
  if (!SdCardFontRegistry::findFamilyRoot(family))
    return fail(error, "not_installed", "no family %s on the card", family);
  if (systemFontRequired(family)) {
    return fail(error, "system_font_required", "%s is the system font: install the other edition before removing it",
                family);
  }
  {
    RenderLock lock;  // the reader, the Latin chain or the UI fallback may stream its files
    sdFontSystem.releaseFamily(family, renderer);
  }
  FontInstaller installer(sdFontSystem.registry());
  const bool removed = installer.deleteFamily(family) == FontInstaller::Error::OK;
  installer.refreshRegistry();
  {
    RenderLock lock;
    sdFontSystem.refreshSystemFallback(renderer);
  }
  sdFontSystem.markRegistryDirty();
  if (sysfont::isEditionFamily(family)) sysfont::check(false);
  if (!removed) return fail(error, "sd_write", "could not remove %s", family);
  LOG_INF(kTag, "Removed %s", family);
  out["family"] = family;
  describeSysfont(out["sysfont"].to<JsonObject>());
  return true;
}

void loop() {
  if (!session.open) return;
  if (session.cancelRequested) {
    endSession(End::Cancelled);
  } else if (bobo::time::millis() - session.touched > logic::kIdleMs) {
    endSession(End::Expired);
  }
}

bool sessionOpen() { return session.open; }

Progress progress() {
  Progress p;
  if (!session.open || session.cancelRequested) return p;
  p.session = session.id;
  copyUtf8(p.family, sizeof(p.family), session.label.empty() ? session.family : session.label);
  if (session.file.open) {
    copyUtf8(p.file, sizeof(p.file), session.file.name);
    p.fileDone = session.file.progress.written;
    p.fileSize = session.file.progress.size;
    p.done = session.doneBytes + p.fileDone;
  } else if (!session.files.empty()) {
    // Between two files the screen keeps the last one (complete) instead of flashing back to waiting.
    copyUtf8(p.file, sizeof(p.file), session.files.back().name);
    p.fileDone = p.fileSize = session.files.back().size;
    p.done = session.doneBytes;
  }
  p.total = session.total;
  return p;
}

void cancel(const uint32_t id) {
  if (session.open && session.id == id) session.cancelRequested = true;
}

}  // namespace fontusb
