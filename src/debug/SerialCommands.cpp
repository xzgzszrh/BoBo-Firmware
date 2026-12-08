#include "SerialCommands.h"
#include <bobo/time.h>
#include <bobo/os.h>
#include <bobo/mem.h>
#include <bobo/sys.h>
// *-gh_release_rc. Release firmware answers no CMD: debug command; the "BOBO:" dev /
// web-setup protocol and BOBO_DIAG (main.cpp) are separate and stay.
#ifndef BOBO_DEV_TOOLS
#define BOBO_DEV_TOOLS 1
#endif

#if !BOBO_DEV_TOOLS
namespace serialcommands {
bool handle(const char*, GfxRenderer&, MappedInputManager&) { return false; }
}  // namespace serialcommands
#else  // BOBO_DEV_TOOLS

#include <Arduino.h>
#include <BoardConfig.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <bobo/storage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <SdPaths.h>
#include <VectorFontSupport.h>
#include <HalBuiltinFont.h>
#include <Utf8.h>
#if CROSSPOINT_VECTOR_FONTS
#include <TtfEpdFont.h>
#endif
#include <WeReadArchiveTar.h>
#include <WeReadPrivateCache.h>
#include <WeReadStore.h>
#include <Epub.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <esp_memory_utils.h>
#include <esp_wifi.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <functional>
#include <string>

#include "BoBoVersion.h"
#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include <bobo/net.h>
#include "SdCardFontSystem.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "activities/ai/AiAbilitiesActivity.h"
#include "activities/onboarding/Onboarding.h"
#include "network/Cellular.h"
#include "activities/boot_sleep/BootActivity.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "activities/reader/WeReadStreamer.h"
#include "apps/WeReadInstall.h"
#include "activities/settings/BoBoAccountActivity.h"
#include "activities/settings/FontDownloadActivity.h"
#include "fontIds.h"
#include "activities/weread/WeReadAccountActivity.h"
#include "activities/weread/WeReadBackground.h"
#include "activities/weread/WeReadBookActivity.h"
#include "activities/weread/WeReadCommunityStore.h"
#include "activities/weread/WeReadReadingSync.h"
#include "activities/weread/WeReadShelfIndex.h"
#include "reading/KOReaderSync.h"
#include "reading/LibraryEvents.h"
#include "reading/LibraryScanner.h"
#include "activities/boboread/BoBoReadActivity.h"
#include "reading/library/LibraryIndexFile.h"
#include "activities/weread/WeReadSkillClient.h"
#include "ai/VoiceDebug.h"
#include "audio/BluetoothAudio.h"
#include "audio/NowPlaying.h"
#include "camera/Camera.h"
#include "activities/ai/CapsulePhotoActivity.h"
#include "activities/ai/CapsuleRecordActivity.h"
#include "activities/moments/MomentActivity.h"
#include "activities/moments/MomentsActivity.h"
#include "moments/MomentStore.h"
#include "activities/settings/BluetoothScanActivity.h"
#include "activities/settings/BluetoothSettingsActivity.h"
#include "activities/settings/BluetoothSpeakerActivity.h"
#include "activities/util/ControlCenterPreview.h"
#include "activities/util/FrontlightPanelActivity.h"
#include "apps/AppLauncher.h"
#include "apps/AppRegistry.h"
#include "apps/CloudApps.h"
#include "mcp/McpService.h"
#include "network/BoBoCloud.h"
#include "network/OtaUpdater.h"
#include "network/WifiDiag.h"
#include "pet/PetHome.h"
#if BOBO_PET_HOME
#include "pet/PetEntry.h"
#endif
#include "debug/R6DevCommands.h"
#include "pomodoro/Pomodoro.h"
#include "power/Power.h"
#include "poster/PosterStore.h"
#include "poster/PosterSync.h"
#include "weather/Weather.h"
#include "components/BrandArt.h"
#include "util/FactoryReset.h"
#include "util/MemoryReclaim.h"
#include "LiteMallocTrace.h"
#include "util/PsramJson.h"
#if CONFIG_IDF_TARGET_ESP32S31
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#endif

namespace serialcommands {
namespace {

struct Context {
  GfxRenderer& renderer;
  MappedInputManager& input;
  bool userActivity;
};

// `arg` is the text after the matched command prefix (empty for exact commands).
using Handler = void (*)(Context& ctx, const String& arg);

struct Command {
  const char* name;
  bool prefix;  // match `name` as a prefix and pass the remainder as `arg`
  Handler run;
  bool requiresWeRead = false;
};

// Commands that only queue a WeRead background job with the argument as its keyword.
struct BackgroundCommand {
  const char* name;
  bool prefix;
  WeReadBackground::Job job;
  int cursor;
};

bool validBookIdArg(const String& arg, std::string& id) {
  id = arg.c_str();
  return WeReadCommunity::validBookId(id);
}

template <typename T>
void pushPreview(Context& ctx) {
  auto activity = makeUniqueNoThrow<T>(ctx.renderer, ctx.input);
  if (activity) activityManager.pushActivity(std::move(activity));
}

// --- Screen capture and previews ------------------------------------------

void screenshotGray(Context& ctx, const String&) {
  RenderLock screenshotLock;
  const uint32_t count = display.getBufferSize() * 8;
  logSerial.printf("SCREENSHOT_GRAY_START:%u\n", count / 4);
  uint8_t packed[128];
  for (uint32_t i = 0; i < count / 4; i += sizeof(packed)) {
    const size_t n = std::min<size_t>(sizeof(packed), count / 4 - i);
    for (size_t j = 0; j < n; ++j) {
      packed[j] = 0;
      for (int k = 0; k < 4; ++k) packed[j] |= ctx.renderer.screenGrayPixel((i + j) * 4 + k) << (6 - k * 2);
    }
    logSerial.write(packed, n);
  }
  logSerial.println("SCREENSHOT_GRAY_END");
}

void screenshot(Context&, const String&) {
  RenderLock screenshotLock;
  const uint32_t bufferSize = display.getBufferSize();
  logSerial.printf("SCREENSHOT_START:%d\n", bufferSize);
  logSerial.write(display.getFrameBuffer(), bufferSize);
  logSerial.printf("SCREENSHOT_END\n");
}

void crashReport(Context&, const String&) {
  logSerial.println("CRASH_REPORT_START");
  bobo::storage::readFileToStream("/crash_report.txt", logSerial, 512);
  logSerial.println("CRASH_REPORT_END");
}

void previewBoot(Context& ctx, const String&) { pushPreview<BootActivity>(ctx); }

void previewSleep(Context& ctx, const String&) { pushPreview<SleepActivity>(ctx); }

// EPD_SLEEP_TEST: the panel power-down enterDeepSleep() relies on (refresh
// drained, analog off, deep sleep; HalDisplay logs it), then wake and repaint.
void epdSleepTest(Context&, const String&) {
  {
    RenderLock lock;
    display.deepSleep();
    bobo::time::delay(1000);
    display.begin();  // clears the framebuffer; the first paint is a clean
  }
  activityManager.requestUpdate(true);
  logSerial.println("OK:EPD_SLEEP_TEST");
}

// EPD_STRESS:<s>: SD writes and reads on a core-1 task (the render task's and
// loop()'s core) for <s> seconds, default 30, while a script taps and turns pages:
// the panel must stay serialized and fully driven under load (measure-stress.ps1).
void epdStress(Context&, const String& arg) {
  const uint32_t seconds = arg.length() ? static_cast<uint32_t>(arg.toInt()) : 30;
  const TaskFunction_t load = [](void* param) {
    const uint32_t until = bobo::time::millis() + static_cast<uint32_t>(reinterpret_cast<uintptr_t>(param)) * 1000;
    uint8_t* block = static_cast<uint8_t*>(malloc(4096));
    uint32_t kb = 0;
    while (block && static_cast<int32_t>(until - bobo::time::millis()) > 0) {
      bobo::storage::File file;
      if (bobo::storage::openFileForWrite("EPD", sdpaths::kEpdStressFile, file)) {
        for (int i = 0; i < 16; ++i) {
          kb += file.write(block, 4096) / 1024;
          bobo::os::sleep_ticks(1);  // like a download between network reads
        }
        file.close();
      }
      if (bobo::storage::openFileForRead("EPD", sdpaths::kEpdStressFile, file)) {
        while (file.read(block, 4096) > 0) bobo::os::sleep_ticks(1);
        file.close();
      }
    }
    free(block);
    bobo::storage::remove(sdpaths::kEpdStressFile);
    logSerial.printf("OK:EPD_STRESS wrote %lu KB\n", static_cast<unsigned long>(kb));
    bobo::os::task_exit();
  };
  if (!bobo::os::spawn({"EpdStress", 4096, 1, bobo::os::Core::App}, load, reinterpret_cast<void*>(static_cast<uintptr_t>(seconds)))) {
    logSerial.println("ERR:EPD_STRESS");
    return;
  }
  logSerial.printf("EPD_STRESS %lus\n", static_cast<unsigned long>(seconds));
}

void setBoboWallpaper(Context&, const String&) {
  SETTINGS.sleepScreen = CrossPointSettings::BOBO_WALLPAPER;
  SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_NEVER;
  SETTINGS.saveToFile();
  logSerial.println("OK:BOBO_WALLPAPER");
}

void keepAwake(Context& ctx, const String&) { ctx.userActivity = true; }

// FONT_STATUS: font settings, then the glyph-cache stats (compressed built-in
// faces: inflate time, hit rate) accumulated since the previous FONT_STATUS.
void fontStatus(Context& ctx, const String&) {
  LOG_INF("FONT", "System=%s Selected=%s size=%u defaultApplied=%u", SdCardFontSystem::SYSTEM_UI_FAMILY,
          SETTINGS.sdFontFamilyName, unsigned(SETTINGS.fontPointSize), unsigned(SETTINGS.boboDefaultFontApplied));
  if (auto* fontCache = ctx.renderer.getFontCacheManager()) fontCache->logStats("font_status");
}

// TEXT_PROBE:<text>: how SMALL / UI_10 / UI_12 measure, truncate (160 px) and ink <text> in
// regular and bold (missing-glyph fallback checks). Draws into the top strip, then restores it.
void textProbe(Context& ctx, const String& arg) {
  constexpr int kW = 480, kH = 40;
  // Scratch for this probe only, in PSRAM (static, the three took 12 KB of internal RAM for good).
  constexpr size_t kRegion = 4096;
  std::unique_ptr<uint8_t, decltype(&heap_caps_free)> scratch(
      static_cast<uint8_t*>(bobo::mem::alloc(3 * kRegion, bobo::mem::Psram | bobo::mem::Byte)), heap_caps_free);
  if (!scratch) {
    logSerial.println("ERR:TEXT_PROBE memory");
    return;
  }
  uint8_t* const saved = scratch.get();
  uint8_t* const blank = saved + kRegion;
  uint8_t* const probe = blank + kRegion;
  RenderLock lock;
  GfxRenderer& r = ctx.renderer;
  const size_t n = r.readFramebufferRegion(0, 0, kW, kH, saved, kRegion);
  if (n == 0) {
    logSerial.println("ERR:TEXT_PROBE region");
    return;
  }
  const auto inkOf = [&](const int font, const char* text, const EpdFontFamily::Style style) {
    r.fillRect(0, 0, kW, kH, false);
    r.readFramebufferRegion(0, 0, kW, kH, blank, kRegion);
    r.drawText(font, 0, 0, text, true, style);
    r.readFramebufferRegion(0, 0, kW, kH, probe, kRegion);
    int ink = 0;
    for (size_t i = 0; i < n; ++i) ink += __builtin_popcount(static_cast<unsigned>(blank[i] ^ probe[i]));
    return ink;
  };
  for (const int font : {SMALL_FONT_ID, UI_10_FONT_ID, UI_12_FONT_ID}) {
    for (const auto style : {EpdFontFamily::REGULAR, EpdFontFamily::BOLD}) {
      const std::string cut = r.truncatedText(font, arg.c_str(), 160, style);
      logSerial.printf("TEXT_PROBE font=%d style=%d width=%d ink=%d cut=\"%s\" cutWidth=%d cutInk=%d\n", font,
                       static_cast<int>(style), r.getTextWidth(font, arg.c_str(), style), inkOf(font, arg.c_str(), style),
                       cut.c_str(), r.getTextWidth(font, cut.c_str(), style), inkOf(font, cut.c_str(), style));
    }
  }
  r.writeFramebufferRegion(0, 0, kW, kH, saved);
}

void setLanguage(Context&, const String& arg) {
  String code = arg;
  code.trim();
  SETTINGS.language = static_cast<uint8_t>(I18n::languageFromCode(code.c_str()));
  SETTINGS.saveToFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  activityManager.goHome(true);
  logSerial.printf("LANG_SET:%s\n", code.c_str());
}

void reboot(Context&, const String&) { bobo::sys::restart(); }

// --- WeRead book store and cache diagnostics --------------------------------

void bookToc(Context&, const String& arg) {
  std::string id;
  if (!validBookIdArg(arg, id)) return;
  bobo::storage::File file;
  uint32_t count = 0;
  auto entry = makeUniqueNoThrow<WeReadStore::TocRecord>();
  if (!entry || !WeReadStore::openToc(WeReadStore::tocPath(id.c_str()), file, count)) return;
  for (uint32_t i = 0; i < count && i < 100; ++i)
    if (WeReadStore::readTocRecord(file, i, *entry))
      LOG_INF("WR", "TOC row=%u uid=%s idx=%u words=%u title=%s", i, entry->chapterUid, entry->chapterIdx,
              entry->wordCount, entry->title);
}

void bookManifest(Context&, const String& arg) {
  std::string id;
  if (!validBookIdArg(arg, id)) return;
  const auto path = WeReadStore::bookDirectory(id.c_str()) + "/info.txt";
  bobo::storage::File file;
  if (bobo::storage::openFileForRead("WR", path, file) && file.size() <= 128 * 1024) {
    logSerial.printf("BOOK_MANIFEST_START:%u\n", unsigned(file.size()));
    file.close();
    bobo::storage::readFileToStream(path.c_str(), logSerial, 512);
    logSerial.println("BOOK_MANIFEST_END");
  }
}

void nativeArchive(Context&, const String& arg) {
  std::string id;
  if (!validBookIdArg(arg, id)) return;
  const auto dir = WeReadStore::bookDirectory(id.c_str());
  auto bytes = makeUniqueNoThrow<uint8_t[]>(1025);
  if (!bytes) return;
  bobo::storage::File file;
  if (bobo::storage::openFileForRead("WR", dir + "/info.txt", file)) {
    const int n = file.read(bytes.get(), 1024);
    if (n > 0) LOG_INF("WRAR", "Manifest: %.*s", n, reinterpret_cast<const char*>(bytes.get()));
    file.close();
  }
  if (!bobo::storage::openFileForRead("WR", dir + "/batch_0000.zip", file)) return;
  for (int i = 0; i < 8 && file.available(); ++i) {
    const uint32_t at = file.position();
    const int n = file.read(bytes.get(), 512);
    WeReadArchive::TarEntry entry;
    const bool parsed = WeReadArchive::parseTarHeader(bytes.get(), n, entry);
    LOG_INF("WRAR", "TAR header offset=%u ok=%u name=%.100s type=%u size=%.12s", at, unsigned(parsed),
            reinterpret_cast<const char*>(bytes.get()), unsigned(bytes[156]),
            reinterpret_cast<const char*>(bytes.get() + 124));
    if (!parsed || entry.end) break;
    file.seek64(uint64_t(at) + 512 + ((uint64_t(entry.size) + 511) / 512) * 512);
  }
}

void cacheDownload(Context&, const String& arg) {
  const std::string id = arg.c_str();
  bobo::storage::File toc;
  uint32_t count = 0;
  if (SETTINGS.wereadNetworkMode == CrossPointSettings::WEREAD_NETWORK_ONLINE && WeReadCommunity::validBookId(id) &&
      WeReadStore::openToc(WeReadStore::tocPath(id.c_str()), toc, count) &&
      WeReadStreamer::requestWholeBook(id.c_str())) {
    WeReadStreamer::start(id.c_str(), 0, count);
    LOG_INF("CACHE", "Background download requested: book=%s chapters=%u", id.c_str(), count);
  }
}

void cacheStatus(Context&, const String& arg) {
  std::string id;
  if (!validBookIdArg(arg, id)) return;
  bobo::storage::File toc;
  uint32_t count = 0, privateCount = 0, plainCount = 0;
  if (WeReadStore::openToc(WeReadStore::tocPath(id.c_str()), toc, count)) {
    const auto bookDir = WeReadStore::bookDirectory(id.c_str());
    for (uint32_t i = 0; i < count; ++i) {
      privateCount += WeReadStore::isPrivateChapterDownloaded(id.c_str(), i);
      plainCount += bobo::storage::exists(WeReadStore::chapterPath(bookDir, i).c_str());
    }
  }
  LOG_INF("CACHE", "book=%s chapters=%u bobo=%u legacy=%u complete=%u", id.c_str(), count, privateCount, plainCount,
          WeReadStore::isBookComplete(id.c_str()));
}

void restoreReaderProgress(Context&, const String& arg) {
  std::string id;
  if (!validBookIdArg(arg, id)) return;
  const auto reader = WeReadStore::bookDirectory(id.c_str()) + "/reader.bobo";
  const auto cache = sdpaths::epubCacheDir(reader);
  LOG_INF("CACHE", "Restore local position: %u", WeReadStore::preparePrivateReaderCache(id.c_str(), cache, true));
}

void benchChapter(Context&, const String& arg) {
  const int colon = arg.lastIndexOf(':');
  if (colon <= 0) return;
  const auto path = WeReadStore::readableChapterPath(WeReadStore::bookDirectory(arg.substring(0, colon).c_str()),
                                                     arg.substring(colon + 1).toInt());
  WeReadPrivateCache::Reader reader;
  auto buffer = makeUniqueNoThrow<uint8_t[]>(1024);
  const auto began = bobo::time::millis();
  uint32_t bytes = 0;
  bool ok = buffer && reader.open(path);
  while (ok && reader.available()) {
    const int got = reader.read(buffer.get(), 1024);
    if (got <= 0)
      ok = false;
    else
      bytes += got;
  }
  LOG_INF("CACHE", "Private read benchmark: ok=%u bytes=%u ms=%lu", unsigned(ok), bytes, bobo::time::millis() - began);
}

void communityProbe(Context&, const String& arg) {
  const int colon = arg.lastIndexOf(':');
  if (colon <= 0) return;
  const String bookId = arg.substring(0, colon);
  WeReadBackground::CommunityRequest request;
  request.chapter = arg.substring(colon + 1).toInt();
  LOG_INF("COMM", "Highlights enabled=%u", WeReadCommunity::highlightsEnabled(bookId.c_str()));
  WeReadBackground::instance().startCommunity(WeReadBackground::Job::Highlights, bookId.c_str(), request);
}

// --- WeRead account, skill and reading sync ---------------------------------

void skillValidate(Context&, const String&) {
  // The same check web setup runs on the configured key.
  LOG_INF("WRSKILL", "validate: internal free %u largest %u", static_cast<unsigned>(bobo::sys::free_heap()),
          static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Internal)));
  const bool ok = WeReadSkill::Client::getInstance().validateApiKey();
  logSerial.printf("SKILL_VALIDATE ok=%d\n", ok ? 1 : 0);
}

void readingDetail(Context&, const String& arg) { WeReadReadingSync::inspectRecord(arg.c_str()); }

void readingStatus(Context&, const String&) {
  LOG_INF("RDSYNC", "pendingBooks=%u pendingSeconds=%u status=%u", WeReadReadingSync::pendingBooks(),
          WeReadReadingSync::pendingSeconds(), unsigned(WeReadReadingSync::status()));
}

void syncPending(Context&, const String&) { WeReadReadingSync::inspectPending(); }

void reauthWeRead(Context& ctx, const String&) {
  auto account = makeUniqueNoThrow<WeReadAccountActivity>(ctx.renderer, ctx.input, true);
  if (account) activityManager.pushActivity(std::move(account));
}

void wereadSignOut(Context&, const String&) {
  WeReadStore::clearSession();
  WeReadSkill::Client::getInstance().invalidateStats();
  WeReadReadingSync::accountUpdated();
  WeReadStore::clearShelf();
  WeReadStore::clearSyncState();
  activityManager.goToWeReadAccount();
  logSerial.println("OK:WEREAD_SIGNOUT");
}

// --- Network ------------------------------------------------------------------

void deviceIp(Context&, const String&) { LOG_INF("NET", "Address=%s", WiFi.localIP().toString().c_str()); }

void networkStatus(Context&, const String&) {
  LOG_INF("NET", "configured=%u radio=%u connected=%u orientation=%u", SETTINGS.wereadNetworkMode,
          static_cast<unsigned>(WiFi.getMode()), WiFi.status() == WL_CONNECTED ? 1U : 0U,
          static_cast<unsigned>(SETTINGS.orientation));
  bobo::net::logStatus();
}

// VOICE:<cmd>: audio path and assistant tests, see ai/VoiceDebug.h.
void voiceCommand(Context&, const String& arg) { voice::debugCommand(arg.c_str()); }

// BT:<cmd>: the Bluetooth audio module, see bt::serialCommand (audio/BluetoothAudio.cpp).
// GO_BT:SETTINGS|SCAN|SPEAKER|CC opens 声音与蓝牙, 添加耳机, 蓝牙音箱 or the control center.
void goBluetooth(Context& ctx, const String& arg) {
  if (arg == "SETTINGS") {
    auto page = makeUniqueNoThrow<BluetoothSettingsActivity>(ctx.renderer, ctx.input);
    if (page) activityManager.replaceActivity(std::move(page));
  } else if (arg == "SCAN") {
    pushPreview<BluetoothScanActivity>(ctx);
  } else if (arg == "SPEAKER") {
    pushPreview<BluetoothSpeakerActivity>(ctx);
  } else if (arg == "CC") {
    pushPreview<FrontlightPanelActivity>(ctx);
  }
}

// NP:SET:<music|radio|podcast>|<playing|paused>|<position s>|<duration s, 0 = live>|<speaker|headset>|
//        <title>|<subtitle>[|<app id>]   a stand-in now-playing session for the control center's card
// NP:CLEAR   no session. See audio/NowPlaying.h; the playback service (S4) replaces the stand-in.
void nowPlayingCommand(Context&, const String& arg) {
  if (!nowplaying::devCommand(arg.c_str())) {
    logSerial.println(
        "ERR:NP SET:<music|radio|podcast>|<playing|paused>|<pos s>|<dur s>|<speaker|headset>|<title>|<subtitle>[|<app>]"
        " | CLEAR");
    return;
  }
  nowplaying::Snapshot s;
  const bool on = nowplaying::snapshot(s);
  logSerial.printf("OK:NP session=%d state=%u source=%u route=%u pos=%lu dur=%lu rev=%lu\n", on ? 1 : 0,
                   unsigned(s.state), unsigned(s.source), unsigned(s.route), static_cast<unsigned long>(s.positionMs),
                   static_cast<unsigned long>(s.durationMs), static_cast<unsigned long>(nowplaying::revision()));
}

// CC:HEADSET:<name>|OFF, CC:NOTICE:LOGIN|FAILED|PENDING:<n>|OFF: control-center stand-ins for
// screenshots (display only; activities/util/ControlCenterPreview.h).
void controlCenterCommand(Context&, const String& arg) {
  if (!ccpreview::command(arg.c_str())) {
    logSerial.println("ERR:CC HEADSET:<name>|OFF | NOTICE:LOGIN|FAILED|PENDING:<n>|OFF");
    return;
  }
  uint32_t pending = 0;
  const auto notice = ccpreview::notice(pending);
  logSerial.printf("OK:CC headset=%s notice=%d pending=%lu\n", ccpreview::headset() ? ccpreview::headset() : "-",
                   int(notice), static_cast<unsigned long>(pending));
}

// WIFI_OFF: the radio down now (once no lease holds it), for cold-join tests.
void wifiOff(Context&, const String&) {
  bobo::net::shutdown();
  logSerial.println("OK:WIFI_OFF");
}

// NET_PROBE[:host]: time DNS, TCP and a full BoBo check-in separately to
// tell a slow resolver or unreachable address apart from slow TLS.
void netProbe(Context&, const String& arg) {
  // `arg` still carries the ':' separator. Explicit diagnostics need no BoBo deployment.
  const bool explicitHost = arg.length() > 1;
  const String host = explicitHost ? arg.substring(1) : String(BOBO_CLOUD_HOST);
  if (!host.length()) {
    logSerial.println("NET_PROBE cloud disabled; specify :host");
    return;
  }
  bobo::net::Lease wifi;
  if (!wifi.wait(static_cast<uint32_t>(wifidiag::knobs().probeWaitMs))) {
    logSerial.println("NET_PROBE no wifi");
    return;
  }
#if CONFIG_IDF_TARGET_ESP32S31
  addrinfo hints = {};
  hints.ai_socktype = SOCK_STREAM;
  for (const int family : {AF_UNSPEC, AF_INET}) {
    hints.ai_family = family;
    addrinfo* res = nullptr;
    const uint32_t t0 = bobo::time::millis();
    const int rc = getaddrinfo(host.c_str(), nullptr, &hints, &res);
    logSerial.printf("NET_PROBE dns family=%d rc=%d ms=%lu\n", family, rc, bobo::time::millis() - t0);
    for (addrinfo* a = res; a; a = a->ai_next) {
      char text[48] = {};
      if (a->ai_family == AF_INET) {
        inet_ntop(AF_INET, &reinterpret_cast<sockaddr_in*>(a->ai_addr)->sin_addr, text, sizeof(text));
      } else if (a->ai_family == AF_INET6) {
        inet_ntop(AF_INET6, &reinterpret_cast<sockaddr_in6*>(a->ai_addr)->sin6_addr, text, sizeof(text));
      }
      logSerial.printf("NET_PROBE   addr family=%d %s\n", a->ai_family, text);
    }
    if (res) freeaddrinfo(res);
  }
#endif
  {
    WiFiClient lan;
    const uint32_t t0 = bobo::time::millis();
    const bool ok = lan.connect(WiFi.gatewayIP(), 80, 5000);
    logSerial.printf("NET_PROBE lan %s:80 ok=%d ms=%lu\n", WiFi.gatewayIP().toString().c_str(), ok, bobo::time::millis() - t0);
    lan.stop();
  }
  IPAddress ip;
  if (WiFi.hostByName(host.c_str(), ip)) {
    WiFiClient tcp;
    const uint32_t t0 = bobo::time::millis();
    const bool ok = tcp.connect(ip, explicitHost ? 443 : BOBO_CLOUD_PORT, 15000);
    logSerial.printf("NET_PROBE tcp %s ok=%d ms=%lu\n", ip.toString().c_str(), ok, bobo::time::millis() - t0);
    tcp.stop();
  }
  const uint32_t t0 = bobo::time::millis();
  const bool ok = bobocloud::checkin("online");
  logSerial.printf("NET_PROBE checkin ok=%d ms=%lu\n", ok, bobo::time::millis() - t0);
}

// WIFI_PROTO:n limits the station to 802.11b/g/n, WIFI_PROTO:ax allows
// 802.11ax again; either way the link is re-associated.
void wifiProto(Context&, const String& arg) {
  const bool ax = arg == "ax";
  uint8_t proto = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
#ifdef WIFI_PROTOCOL_11AX
  if (ax) proto |= WIFI_PROTOCOL_11AX;
#endif
  esp_wifi_disconnect();
  const esp_err_t err = esp_wifi_set_protocol(WIFI_IF_STA, proto);
  esp_wifi_connect();
  logSerial.printf("OK:WIFI_PROTO:%s err=%d\n", ax ? "ax" : "n", static_cast<int>(err));
}

// WIFI_KNOB[:key=value,...]: Wi-Fi measurement knobs, RAM only (network/WifiDiag.h): tx (0.25 dBm,
// 0 = no cap), proto (n|ax), ps, rx/ampdu/win (the driver's next cold start), direct (ms), dhcpkick
// (ms, 0 = off), wait (NET_PROBE's wait, ms), hook (0/1).
void wifiKnob(Context&, const String& arg) {
  auto k = wifidiag::knobs();
  String spec = arg.startsWith(":") ? arg.substring(1) : arg;
  while (spec.length()) {
    const int comma = spec.indexOf(',');
    const String item = comma < 0 ? spec : spec.substring(0, comma);
    spec = comma < 0 ? String() : spec.substring(comma + 1);
    const int eq = item.indexOf('=');
    if (eq < 0) continue;
    const String key = item.substring(0, eq);
    const String value = item.substring(eq + 1);
    const int v = value.toInt();
    if (key == "tx") k.txCap = v;
    else if (key == "proto") k.proto = value == "ax" ? 0 : (value == "n" ? 1 : v);
    else if (key == "ps") k.ps = v;
    else if (key == "rx") k.staticRx = v;
    else if (key == "ampdu") k.ampduRx = v;
    else if (key == "win") k.rxBaWin = v;
    else if (key == "direct") k.directMs = v;
    else if (key == "dhcpkick") k.dhcpKickMs = v;
    else if (key == "wait") k.probeWaitMs = v;
    else if (key == "hook") k.hook = v;
    else if (key == "sync") k.sync = v;
    else if (key == "keep") k.keep = v;
  }
  wifidiag::setKnobs(k);
  logSerial.printf("OK:WIFI_KNOB %s\n", wifidiag::describe().c_str());
}

// WIFI_PS:0 keeps the radio awake, WIFI_PS:1 restores modem sleep.
void wifiPowerSave(Context&, const String& arg) {
  const esp_err_t err = esp_wifi_set_ps(arg.toInt() ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
  wifi_ps_type_t ps = WIFI_PS_NONE;
  esp_wifi_get_ps(&ps);
  logSerial.printf("OK:WIFI_PS:%d err=%d\n", static_cast<int>(ps), static_cast<int>(err));
}

// OTA_RELEASE:<releaseId>: install that cloud release through the same
// path as the update page (rollback included), then reboot on success.
void otaRelease(Context&, const String& arg) {
  bobocloud::UpdateInfo info;
  const int found = bobocloud::fetchRelease(arg.c_str(), info);
  logSerial.printf("OTA_RELEASE fetch=%d version=%s build=%d size=%d\n", found, info.version.c_str(), info.build,
                   static_cast<int>(info.size));
  if (found <= 0) return;
  OtaUpdater updater;
  const uint32_t t0 = bobo::time::millis();
  const auto result = updater.installUpdate(info, true);
  logSerial.printf("OTA_RELEASE result=%d ms=%lu\n", static_cast<int>(result), bobo::time::millis() - t0);
  if (result == OtaUpdater::OK) {
    bobo::time::delay(500);
    bobo::sys::restart();
  }
}

// --- EPDiy panel tuning -------------------------------------------------------

// MEM: heap ledger (internal free / lowest since boot / largest block, PSRAM).
void memReport(Context&, const String&) {
  logSerial.printf("OK:MEM internal free=%u min=%u largest=%u psram free=%u largest=%u tasks=%u\n",
                   static_cast<unsigned>(bobo::mem::free_size(bobo::mem::Internal)),
                   static_cast<unsigned>(bobo::mem::min_free_size(bobo::mem::Internal)),
                   static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Internal)),
                   static_cast<unsigned>(bobo::mem::free_size(bobo::mem::Psram)),
                   static_cast<unsigned>(bobo::mem::largest_free_block(bobo::mem::Psram)),
                   static_cast<unsigned>(uxTaskGetNumberOfTasks()));
}

// MEM:RECLAIM: run the app-launch reclaim (caches, then the reader font)
// regardless of headroom, then report like MEM.
void memReclaim(Context& ctx, const String& arg) {
  MemoryReclaim::ensurePsram(ctx.renderer, static_cast<size_t>(-1), static_cast<size_t>(-1), "serial");
  memReport(ctx, arg);
}

// uxTaskGetSystemState() and TaskStatus_t::xCoreID need the FreeRTOS trace facility,
// which the ESP32-S31 sdkconfig leaves off: there TASKS and CPU only answer ERR.
#if configUSE_TRACE_FACILITY == 1 && configTASKLIST_INCLUDE_COREID == 1
// TASKS: every task with its stack (size, least ever free, internal or PSRAM), then the
// internal heap's used blocks by size, so the RAM can be put to names. The stack size is
// that of the heap block holding the stack (0: a static stack).
struct TaskStacks {
  TaskStatus_t* tasks;
  UBaseType_t count;
  size_t* sizes;
  size_t bucketCount[6];
  size_t bucketBytes[6];
};

bool walkStacks(walker_heap_into_t heap, walker_block_info_t block, void* user) {
  auto& s = *static_cast<TaskStacks*>(user);
  if (!block.used) return true;
  const auto at = reinterpret_cast<uintptr_t>(block.ptr);
  for (UBaseType_t i = 0; i < s.count; ++i) {
    const auto base = reinterpret_cast<uintptr_t>(s.tasks[i].pxStackBase);
    if (base >= at && base < at + block.size) s.sizes[i] = block.size;
  }
  if (!esp_ptr_external_ram(block.ptr)) {
    static constexpr size_t kLimits[] = {64, 256, 1024, 4096, 16384};
    size_t b = 0;
    while (b < 5 && block.size > kLimits[b]) ++b;
    ++s.bucketCount[b];
    s.bucketBytes[b] += block.size;
  }
  (void)heap;
  return true;
}

void taskReport(Context&, const String&) {
  const UBaseType_t room = uxTaskGetNumberOfTasks() + 4;
  TaskStacks s{};
  s.tasks = static_cast<TaskStatus_t*>(bobo::mem::alloc(room * sizeof(TaskStatus_t), bobo::mem::Psram));
  s.sizes = static_cast<size_t*>(bobo::mem::calloc(room, sizeof(size_t), bobo::mem::Psram));
  if (!s.tasks || !s.sizes) {
    bobo::mem::free(s.tasks);
    bobo::mem::free(s.sizes);
    logSerial.println("ERR:TASKS");
    return;
  }
  uint32_t runTime = 0;
  s.count = uxTaskGetSystemState(s.tasks, room, &runTime);
  heap_caps_walk_all(walkStacks, &s);
  size_t internal = 0, psram = 0;
  for (UBaseType_t i = 0; i < s.count; ++i) {
    const TaskStatus_t& t = s.tasks[i];
    const bool inPsram = esp_ptr_external_ram(t.pxStackBase);
    (inPsram ? psram : internal) += s.sizes[i];
    logSerial.printf("TASK %-16s core=%d prio=%2u stack=%5u minfree=%5u %s\n", t.pcTaskName,
                     t.xCoreID == tskNO_AFFINITY ? -1 : static_cast<int>(t.xCoreID),
                     static_cast<unsigned>(t.uxCurrentPriority), static_cast<unsigned>(s.sizes[i]),
                     static_cast<unsigned>(t.usStackHighWaterMark), inPsram ? "psram" : "internal");
  }
  static constexpr const char* kBuckets[] = {"<=64", "<=256", "<=1K", "<=4K", "<=16K", ">16K"};
  for (size_t b = 0; b < 6; ++b) {
    logSerial.printf("HEAPBLOCKS internal %-6s n=%5u bytes=%6u\n", kBuckets[b], static_cast<unsigned>(s.bucketCount[b]),
                     static_cast<unsigned>(s.bucketBytes[b]));
  }
  logSerial.printf("OK:TASKS n=%u stacks internal=%u psram=%u\n", static_cast<unsigned>(s.count),
                   static_cast<unsigned>(internal), static_cast<unsigned>(psram));
  bobo::mem::free(s.tasks);
  bobo::mem::free(s.sizes);
}

// CPU:START, then CPU:STOP: each task's share of a core between the two (FreeRTOS
// run-time stats), so what is busy while a page loads or the UI stalls has a name.
struct CpuSample {
  bobo::os::TaskHandle handle;
  uint32_t runTime;
};
CpuSample s_cpuStart[48];
UBaseType_t s_cpuStartCount = 0;
uint32_t s_cpuStartTotal = 0;

void cpuCommand(Context&, const String& arg) {
  const UBaseType_t room = uxTaskGetNumberOfTasks() + 4;
  auto* tasks = static_cast<TaskStatus_t*>(bobo::mem::alloc(room * sizeof(TaskStatus_t), bobo::mem::Psram));
  if (!tasks) {
    logSerial.println("ERR:CPU");
    return;
  }
  uint32_t total = 0;
  const UBaseType_t n = uxTaskGetSystemState(tasks, room, &total);
  if (arg == "START") {
    s_cpuStartCount = std::min<UBaseType_t>(n, 48);
    for (UBaseType_t i = 0; i < s_cpuStartCount; ++i) s_cpuStart[i] = {tasks[i].xHandle, tasks[i].ulRunTimeCounter};
    s_cpuStartTotal = total;
    logSerial.printf("OK:CPU:START tasks=%u\n", static_cast<unsigned>(n));
  } else {
    const uint32_t window = total - s_cpuStartTotal;
    for (UBaseType_t i = 0; i < n && window; ++i) {
      uint32_t before = 0;
      for (UBaseType_t j = 0; j < s_cpuStartCount; ++j) {
        if (s_cpuStart[j].handle == tasks[i].xHandle) before = s_cpuStart[j].runTime;
      }
      const uint32_t used = tasks[i].ulRunTimeCounter - before;
      if (used * 200ULL < window) continue;  // under 0.5 %
      logSerial.printf("CPU %-16s core=%d %3u.%u%%\n", tasks[i].pcTaskName,
                       tasks[i].xCoreID == tskNO_AFFINITY ? -1 : static_cast<int>(tasks[i].xCoreID),
                       static_cast<unsigned>(used * 100ULL / window), static_cast<unsigned>(used * 1000ULL / window % 10));
    }
    logSerial.printf("OK:CPU:STOP window=%lums\n", static_cast<unsigned long>(window / 1000));
  }
  bobo::mem::free(tasks);
}
#else
void taskReport(Context&, const String&) { logSerial.println("ERR:TASKS"); }
void cpuCommand(Context&, const String&) { logSerial.println("ERR:CPU"); }
#endif

// MEMINFO: internal heap by region, then every block of the internal heap
// (address, size, used/free) so the big consumers can be named offline:
// 304-byte runs are the EPD line queues, ~1.6 KB runs the Wi-Fi buffers,
// 4096/8192 the task stacks. Several thousand lines; capture with a log step.
// FONTBENCH[:n]: how long the built-in reading font (embedded in the app, FreeType)
// takes to rasterize UI text at the UI sizes, on a fresh face the live UI never
// sees. The text is every ideograph of every UI string in the current language,
// in first-use order; n (default 200) is the "one page" sample timed first.
// Prints the cold time per glyph for that page and for the rest, the warm
// (cached) time, and the PSRAM the cache took. Read-only: nothing is drawn.
#if CROSSPOINT_VECTOR_FONTS
void benchAppendUtf8(std::string& out, const uint32_t cp) {
  if (cp < 0x80) {
    out += static_cast<char>(cp);
  } else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

void fontBench(Context&, const String& arg) {
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  static constexpr uint16_t kUiPoints[] = {10, 12, 15};
#else
  static constexpr uint16_t kUiPoints[] = {8, 10, 12};
#endif
  if (!HalBuiltinFont::data()) {
    logSerial.println("ERR:FONTBENCH no built-in font");
    return;
  }
  // Every ideograph of every UI string, first use first.
  std::vector<uint32_t> cps;
  std::vector<uint32_t> seen;  // sorted, for the membership test
  for (uint16_t id = 0; id < static_cast<uint16_t>(StrId::_COUNT); ++id) {
    const char* s = I18n::getInstance().get(static_cast<StrId>(id));
    if (!s) continue;
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    while (*p != '\0') {
      const uint32_t cp = utf8NextCodepoint(&p);
      if (!((cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF))) continue;
      const auto it = std::lower_bound(seen.begin(), seen.end(), cp);
      if (it != seen.end() && *it == cp) continue;
      seen.insert(it, cp);
      cps.push_back(cp);
    }
  }
  const int requested = arg.length() > 1 ? arg.substring(1).toInt() : 200;
  const size_t page = std::min(cps.size(), static_cast<size_t>(requested > 0 ? requested : 200));
  std::string pageText;
  std::string restText;
  for (size_t i = 0; i < cps.size(); ++i) benchAppendUtf8(i < page ? pageText : restText, cps[i]);
  logSerial.printf("FONTBENCH ui ideographs=%u page=%u font=%u bytes\n", static_cast<unsigned>(cps.size()),
                   static_cast<unsigned>(page), static_cast<unsigned>(HalBuiltinFont::size()));

  for (const uint16_t pt : kUiPoints) {
    const size_t psram0 = bobo::mem::free_size(bobo::mem::Psram);
    const size_t internal0 = bobo::mem::free_size(bobo::mem::Internal | bobo::mem::Byte);
    auto font = makeUniqueNoThrow<TtfEpdFont>();
    if (!font) {
      logSerial.println("ERR:FONTBENCH out of memory");
      return;
    }
    font->addResidentSource(0, HalBuiltinFont::data(), HalBuiltinFont::size());
    // Room for every UI ideograph (the live UI faces cap at 96-192 KB / 768-1024 glyphs).
    const int64_t t0 = esp_timer_get_time();
    if (!font->load(pt, true, 1024 * 1024, 4096)) {
      logSerial.printf("ERR:FONTBENCH load %u pt failed\n", pt);
      continue;
    }
    const int64_t t1 = esp_timer_get_time();
    font->addCoverage(pageText.c_str());  // the first page: face init + cold glyphs
    const int64_t t2 = esp_timer_get_time();
    font->addCoverage(restText.c_str());  // everything else the UI can show, cold
    const int64_t t3 = esp_timer_get_time();
    font->addCoverage(pageText.c_str());  // the first page again: cache hits
    const int64_t t4 = esp_timer_get_time();
    const size_t psram1 = bobo::mem::free_size(bobo::mem::Psram);
    const size_t internal1 = bobo::mem::free_size(bobo::mem::Internal | bobo::mem::Byte);
    const size_t rest = cps.size() - page;
    logSerial.printf(
        "FONTBENCH %upt load=%lums page_cold=%lums (%luus/glyph) rest_cold=%lums (%luus/glyph) page_warm=%luus "
        "psram=%uKB internal=%uKB\n",
        pt, static_cast<unsigned long>((t1 - t0) / 1000), static_cast<unsigned long>((t2 - t1) / 1000),
        page ? static_cast<unsigned long>((t2 - t1) / static_cast<int64_t>(page)) : 0UL,
        static_cast<unsigned long>((t3 - t2) / 1000),
        rest ? static_cast<unsigned long>((t3 - t2) / static_cast<int64_t>(rest)) : 0UL,
        static_cast<unsigned long>(t4 - t3), static_cast<unsigned>(psram0 > psram1 ? (psram0 - psram1) / 1024 : 0),
        static_cast<unsigned>(internal0 > internal1 ? (internal0 - internal1) / 1024 : 0));
    bobo::time::delay(1);  // let the idle task run between sizes
  }
  logSerial.println("OK:FONTBENCH");
}
#endif  // CROSSPOINT_VECTOR_FONTS

// MTRACE: the recorded heap allocations of 1 KB or more (debug/LiteMallocTrace.cpp; env e39p1_trace).
void mallocTrace(Context&, const String&) { litetrace::dump(logSerial); }

void memInfo(Context&, const String& arg) {
  logSerial.println("MEMINFO:BEGIN");
  heap_caps_print_heap_info(MALLOC_CAP_INTERNAL);
  if (arg != "brief" && arg != ":brief") {  // MEMINFO:brief arrives with its colon
    logSerial.println("MEMINFO:BLOCKS");
    heap_caps_dump(MALLOC_CAP_INTERNAL);
  }
  logSerial.println("MEMINFO:END");
}

#if FREEINK_DRIVER_EPDIY
#if CROSSPOINT_VECTOR_FONTS
// GO_FONTS: the cloud font library screen (download / update / delete families).
void goFonts(Context& ctx, const String&) {
  pushPreview<FontDownloadActivity>(ctx);
  logSerial.println("OK:GO_FONTS");
}

#endif  // CROSSPOINT_VECTOR_FONTS
#endif  // FREEINK_DRIVER_EPDIY

// --- Navigation and input injection -------------------------------------------

// The first-boot guide from its first page (as 设置 › 系统 › 新手引导).
void goGuide(Context&, const String&) {
  onboarding::replay();
  logSerial.println("OK:GO_GUIDE");
}

// GUIDE:STATE prints the stored done flag; GUIDE:RESET clears it; GUIDE:FIRST opens the
// first-boot guide (onboarding::start), as at a fresh device's boot.
// BRAND:<page>: the brand art for review (components/BrandArt.h gallery()).
void brandCommand(Context& ctx, const String& arg) {
  const int page = arg.toInt();
  {
    RenderLock lock;
    brand::gallery(ctx.renderer, page);
    ctx.renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
  logSerial.printf("OK:BRAND %d of %d\n", page, brand::galleryPages());
}

void guideCommand(Context&, const String& arg) {
  if (arg == "RESET") {
    onboarding::clearDone();
  } else if (arg == "FIRST") {
    onboarding::start();
  } else if (arg != "STATE") {
    logSerial.println("GUIDE: STATE | RESET | FIRST");
    return;
  }
  logSerial.printf("OK:GUIDE %s done=%d ver=%d needed=%d\n", arg.c_str(), onboarding::doneStored() ? 1 : 0,
                   onboarding::seenVersion(), onboarding::needed() ? 1 : 0);
}

void goAbilities(Context& ctx, const String&) {
  pushPreview<AiAbilitiesActivity>(ctx);
  logSerial.println("OK:GO_ABILITIES");
}

// CELL:AT:<command> one AT command to the 4G module (its link must run); CELL:USE:4G | USE:WIFI
// picks what carries the network, as the control center's key does.
void cellCommand(Context&, const String& arg) {
  if (arg.startsWith("AT:")) {
    const std::string reply = cellular::debugAt(arg.c_str() + 3);
    logSerial.printf("CELL:AT %s -> %s\n", arg.c_str() + 3, reply.c_str());
    return;
  }
  if (arg == "USE:4G" || arg == "USE:WIFI") {
    SETTINGS.wereadNetworkMode = CrossPointSettings::WEREAD_NETWORK_ONLINE;
    SETTINGS.netTransport = arg == "USE:4G" ? 1 : 0;
    SETTINGS.saveToFile();
    if (SETTINGS.netTransport == 1 && !cellular::known()) cellular::probe();
    bobo::net::shutdown();
    bobo::net::request();
    logSerial.printf("OK:CELL:%s\n", arg.c_str());
    return;
  }
  if (arg.startsWith("SIM:")) {
    const String which = arg.substring(4);
    if (which != "AUTO" && which != "TRAY" && which != "BUILTIN") {
      logSerial.println("CELL:SIM: AUTO | TRAY | BUILTIN");
      return;
    }
    SETTINGS.cellSimSlot = which == "TRAY"      ? CrossPointSettings::CELL_SIM_TRAY
                           : which == "BUILTIN" ? CrossPointSettings::CELL_SIM_BUILTIN
                                                : CrossPointSettings::CELL_SIM_AUTO;
    SETTINGS.saveToFile();
    cellular::retry();
    logSerial.printf("OK:CELL:SIM:%s\n", which.c_str());
    return;
  }
  logSerial.println("CELL: AT:<command> | USE:4G | USE:WIFI | SIM:AUTO|TRAY|BUILTIN");
}

void goHome(Context&, const String&) {
  activityManager.goHome(true);
  logSerial.println("OK:GO_HOME");
}

// GO_SETTINGS opens the root; GO_SETTINGS:<n> the page with SettingPage value n.
void goSettings(Context&, const String& arg) { activityManager.goToSettings(arg.toInt()); }

void goTransfer(Context&, const String&) { activityManager.goToFileTransfer(); }

// GO_USB_DRIVE: 文件传输 -> USB 磁盘 directly (a no-op in builds without FREEINK_CAP_USB_MSC).
void goUsbDrive(Context&, const String&) {
  logSerial.println("OK:GO_USB_DRIVE");
  activityManager.goToUsbDrive();
}

void goShelf(Context&, const String&) {
  activityManager.goToShelf();
  logSerial.println("OK:GO_SHELF");
}

void goMe(Context&, const String&) {
  activityManager.goToMe();
  logSerial.println("OK:GO_ME");
}

// ME_SETTINGS: the persisted AI 助手 settings (设置 › AI 助手) and the voice chat volume
// (设置 › 声音与触感).
void meSettings(Context&, const String&) {
  logSerial.printf("OK:ME_SETTINGS aiVoiceRoute=%u aiBargeIn=%u aiWebSearch=%u speakerVolume=%u aiService=%s\n",
                   unsigned(SETTINGS.aiVoiceRoute), unsigned(SETTINGS.aiBargeIn), unsigned(SETTINGS.aiWebSearch),
                   unsigned(SETTINGS.speakerVolume), SETTINGS.aiService);
}

void goApps(Context&, const String&) {
  activityManager.goToApps();
  logSerial.println("OK:GO_APPS");
}

// --- Cloud apps -----------------------------------------------------------------

struct CloudCommand {
  bool list = false;
  bool raw = false;
  std::string tool;
  std::string args;
};

const char* cloudStatusName(const apps::cloud::Status status) {
  switch (status) {
    case apps::cloud::Status::Ready:
      return "ready";
    case apps::cloud::Status::NeedsSetup:
      return "needs_setup";
    case apps::cloud::Status::AuthRequired:
      return "auth_required";
    case apps::cloud::Status::Disabled:
      return "disabled";
    case apps::cloud::Status::Missing:
      return "missing";
    case apps::cloud::Status::Error:
      break;
  }
  return "error";
}

// The structure of a tool result without its values (which may be personal):
// what a ui.json author needs for `items` paths and row templates.
void logShape(JsonVariantConst v, const std::string& path, const int depth, int& lines) {
  if (lines >= 160) return;
  if (v.is<JsonObjectConst>()) {
    if (depth >= 7) return;
    for (JsonPairConst kv : v.as<JsonObjectConst>()) {
      const std::string child = path.empty() ? std::string(kv.key().c_str()) : path + "." + kv.key().c_str();
      logShape(kv.value(), child, depth + 1, lines);
      if (lines >= 160) return;
    }
  } else if (v.is<JsonArrayConst>()) {
    ++lines;
    logSerial.printf("SHAPE %s [%u]\n", path.c_str(), static_cast<unsigned>(v.as<JsonArrayConst>().size()));
    if (depth < 7 && v.as<JsonArrayConst>().size() > 0) logShape(v[0], path + ".0", depth + 1, lines);
  } else {
    ++lines;
    const char* type = v.is<const char*>() ? "string" : v.is<bool>() ? "bool" : v.is<long long>() ? "int" : "number";
    logSerial.printf("SHAPE %s %s\n", path.c_str(), v.isNull() ? "null" : type);
  }
}

void cloudCommandTask(void* arg) {
  std::unique_ptr<CloudCommand> cmd(static_cast<CloudCommand*>(arg));
  if (cmd->list) {  // the cloud calls bring the radio up
    apps::cloud::SnapshotPtr snapshot;
    const auto outcome = apps::cloud::refresh(snapshot);
    if (outcome != apps::cloud::ListOutcome::Ok || !snapshot) {
      logSerial.printf("ERR:APPS cloud list failed (%d: 1 offline, 2 not bound, 3 server)\n",
                       static_cast<int>(outcome));
    } else {
      for (const auto& c : snapshot->connections)
        logSerial.printf("CLOUD %s app=%s prefix=%s \"%s\" kind=%s status=%s enabled=%d tools=%u\n", c.id.c_str(),
                         c.app.empty() ? "-" : c.app.c_str(), c.prefix.c_str(), c.name.c_str(),
                         c.remote ? "remote" : "app", cloudStatusName(c.status), c.enabled,
                         static_cast<unsigned>(c.tools.size()));
      logSerial.printf("OK:APPS %u connections\n", static_cast<unsigned>(snapshot->connections.size()));
    }
  } else {
    const uint32_t started = bobo::time::millis();
    const auto out = apps::cloud::call(cmd->tool, cmd->args, std::string());
    const unsigned long ms = bobo::time::millis() - started;
    if (out.error != apps::cloud::CallError::None || !out.result) {
      logSerial.printf("ERR:APPS call %s (%lu ms) error=%d %s\n", cmd->tool.c_str(), ms, static_cast<int>(out.error),
                       out.message.c_str());
    } else {
      const auto& r = *out.result;
      const size_t size = r.isJson ? measureJson(r.json) : r.text.size();
      logSerial.printf("OK:APPS call %s (%lu ms) json=%d truncated=%d %u bytes\n", cmd->tool.c_str(), ms, r.isJson,
                       r.truncated, static_cast<unsigned>(size));
      int lines = 0;
      if (r.isJson) logShape(r.json.as<JsonVariantConst>(), std::string(), 0, lines);
      if (cmd->raw) {
        std::string text;
        if (r.isJson)
          serializeJson(r.json, text);
        else
          text = r.text.c_str();
        if (text.size() > 4000) text.resize(4000);
        logSerial.printf("RAW %s\n", text.c_str());
      }
    }
  }
  bobo::os::task_exit();
}

void startCloudCommand(std::unique_ptr<CloudCommand> cmd) {
  CloudCommand* raw = cmd.release();
  if (!bobo::os::spawn({"apps_cmd", 12 * 1024, 1, bobo::os::Core::Background}, cloudCommandTask, raw)) {
    delete raw;
    logSerial.println("ERR:APPS cannot start task");
  }
}

// APPS:UI:<id>: checks the app's ui.json: screens, kinds and `open` targets.
void checkUi(const std::string& id) {
  std::string text;
  JsonDocument manifest(psramJson());
  if (!bobo::storage::readFileToString("APPS", apps::appFile(id, "app.json"), 32 * 1024, text) ||
      deserializeJson(manifest, text)) {
    logSerial.println("ERR:APPS no app.json");
    return;
  }
  const char* name = manifest["ui"] | "";
  JsonDocument ui(psramJson());
  if (!name[0] || !bobo::storage::readFileToString("APPS", apps::appFile(id, name), 64 * 1024, text)) {
    logSerial.println("ERR:APPS app.json names no readable ui file");
    return;
  }
  const auto err = deserializeJson(ui, text, DeserializationOption::NestingLimit(24));
  if (err) {
    logSerial.printf("ERR:APPS %s: %s\n", name, err.c_str());
    return;
  }
  JsonObjectConst screens = ui["screens"].as<JsonObjectConst>();
  int problems = 0;
  const char* home = ui["home"] | "home";
  if (screens[home].isNull()) {
    logSerial.printf("UI home screen \"%s\" missing\n", home);
    ++problems;
  }
  // Every "open" anywhere must name a screen.
  std::vector<std::pair<std::string, JsonVariantConst>> stack;
  for (JsonPairConst kv : screens) {
    const char* kind = kv.value()["kind"] | "menu";
    static constexpr const char* kKinds[] = {"menu", "list", "detail", "form", "text", "markdown", "json"};
    bool known = false;
    for (const char* k : kKinds) known |= !strcmp(k, kind);
    if (!known) {
      logSerial.printf("UI %s: unknown kind \"%s\"\n", kv.key().c_str(), kind);
      ++problems;
    }
    stack.emplace_back(kv.key().c_str(), kv.value());
  }
  while (!stack.empty()) {
    auto [where, node] = stack.back();
    stack.pop_back();
    if (node.is<JsonObjectConst>()) {
      const char* open = node["open"] | "";
      if (open[0] && !strstr(open, "{{") && screens[open].isNull()) {
        logSerial.printf("UI %s: opens missing screen \"%s\"\n", where.c_str(), open);
        ++problems;
      }
      for (JsonPairConst kv : node.as<JsonObjectConst>()) stack.emplace_back(where, kv.value());
    } else if (node.is<JsonArrayConst>()) {
      for (JsonVariantConst v : node.as<JsonArrayConst>()) stack.emplace_back(where, v);
    }
  }
  logSerial.printf("%s:APPS ui %u screens, %d problems\n", problems ? "ERR" : "OK",
                   static_cast<unsigned>(screens.size()), problems);
}

// APPS:LIST | APPS:OPEN:<id> | APPS:CLOUD | APPS:CALL:<tool> <json> |
// APPS:CALLRAW:<tool> <json> | APPS:UI:<id>
void appsCommand(Context& ctx, const String& arg) {
  if (arg == "LIST") {
    apps::registry().invalidate();
    for (const auto& app : apps::registry().list())
      logSerial.printf("APP %s \"%s\" v%s elf=%d lua=%d mcp=%d ui=%d settings=%d icon=%d\n", app.id.c_str(),
                       app.label(), app.version.c_str(), app.hasElf, app.hasLua, app.hasMcp, app.hasUi, app.hasSettings,
                       app.hasIcon);
    logSerial.println("OK:APPS");
  } else if (arg == "CLOUD") {
    auto cmd = makeUniqueNoThrow<CloudCommand>();
    if (!cmd) return;
    cmd->list = true;
    startCloudCommand(std::move(cmd));
  } else if (arg.startsWith("CALL:") || arg.startsWith("CALLRAW:")) {
    auto cmd = makeUniqueNoThrow<CloudCommand>();
    if (!cmd) return;
    cmd->raw = arg.startsWith("CALLRAW:");
    const String rest = arg.substring(arg.indexOf(':') + 1);
    const int space = rest.indexOf(' ');
    cmd->tool = (space < 0 ? rest : rest.substring(0, space)).c_str();
    cmd->args = space < 0 ? "{}" : rest.substring(space + 1).c_str();
    startCloudCommand(std::move(cmd));
  } else if (arg.startsWith("UI:")) {
    checkUi(arg.substring(3).c_str());
  } else if (arg.startsWith("OPEN:")) {
    const apps::AppInfo* app = apps::registry().find(arg.substring(5).c_str());
    auto screen = app ? apps::makeAppActivity(*app, ctx.renderer, ctx.input) : nullptr;
    if (!screen) {
      logSerial.println("ERR:APPS no such app");
      return;
    }
    activityManager.pushActivity(std::move(screen));
    logSerial.println("OK:APPS");
  } else {
    logSerial.println("ERR:APPS LIST | OPEN:<id> | CLOUD | CALL:<tool> <json> | CALLRAW:<tool> <json> | UI:<id>");
  }
}

// MCP:TOOLS (or LIST) | MCP:CALL:<tool> <json args> | MCP:REFRESH |
// MCP:STATUS. Goes through mcp::service(), the same catalog and task a voice
// session uses (remote tool lists need Wi-Fi), so tools can be tested
// without a voice service. CALL waits here for the result.
void mcpCommand(Context&, const String& arg) {
  auto& service = mcp::service();
  if (arg == "TOOLS" || arg == "LIST") {
    const mcp::ToolListPtr list = service.tools(30000);
    for (const auto& tool : list->tools)
      logSerial.printf("TOOL %s: %.80s\n", tool.name.c_str(), tool.description.c_str());
    logSerial.printf("OK:MCP %u tools\n", static_cast<unsigned>(list->tools.size()));
  } else if (arg.startsWith("CALL:")) {
    const String rest = arg.substring(5);
    const int space = rest.indexOf(' ');
    const String name = space < 0 ? rest : rest.substring(0, space);
    const String args = space < 0 ? String("{}") : rest.substring(space + 1);
    std::string out;
    const uint32_t start = bobo::time::millis();
    const bool ok = service.call(name.c_str(), args.c_str(), out, mcp::Service::kDefaultTimeoutMs);
    logSerial.printf("%s:MCP (%lu ms) %s\n", ok ? "OK" : "ERR", bobo::time::millis() - start, out.c_str());
  } else if (arg == "REFRESH") {
    service.invalidate();
    service.tools(0);  // rebuilds on the service task
    logSerial.println("OK:MCP refreshing");
  } else if (arg == "STATUS") {
    const auto s = service.stats();
    logSerial.printf("MCP_STATUS running=%d current=%d tools=%u pending=%u builds=%u stack_free=%u\n", s.running,
                     s.current, static_cast<unsigned>(s.tools), static_cast<unsigned>(s.pending),
                     static_cast<unsigned>(s.builds), static_cast<unsigned>(s.stackFree));
  } else {
    logSerial.println("ERR:MCP TOOLS | CALL:<tool> <json> | REFRESH | STATUS");
  }
}

void goAccount(Context&, const String&) {
  activityManager.goToWeReadAccount();
  logSerial.println("OK:GO_ACCOUNT");
}

void goBoBo(Context& ctx, const String&) {
  activityManager.pushActivity(std::make_unique<BoBoAccountActivity>(ctx.renderer, ctx.input));
  logSerial.println("OK:GO_BOBO");
}

void longTap(Context&, const String& arg) {
  const int colon = arg.indexOf(':');
  if (colon <= 0) return;
  MappedInputManager::injectLongTap(arg.substring(0, colon).toInt(), arg.substring(colon + 1).toInt());
  logSerial.println("OK:LONG_TAP");
}

void tap(Context&, const String& arg) {
  const int colon = arg.indexOf(':');
  if (colon < 0) return;
  const int x = arg.substring(0, colon).toInt();
  const int y = arg.substring(colon + 1).toInt();
  MappedInputManager::injectTap(x, y);
  logSerial.printf("OK:TAP:%d:%d\n", x, y);
}

// SWIPE:x1:y1:x2:y2, portrait UI coords like TAP:.
void swipe(Context&, const String& arg) {
  int v[4] = {};
  int from = 0;
  for (int i = 0; i < 4; ++i) {
    const int colon = i < 3 ? arg.indexOf(':', from) : static_cast<int>(arg.length());
    if (colon < 0) {
      logSerial.println("ERR:SWIPE:x1:y1:x2:y2");
      return;
    }
    v[i] = arg.substring(from, colon).toInt();
    from = colon + 1;
  }
  MappedInputManager::injectSwipe(v[0], v[1], v[2], v[3]);
  logSerial.printf("OK:SWIPE:%d:%d:%d:%d\n", v[0], v[1], v[2], v[3]);
}

// POMO:START|PAUSE|RESUME|STOP|SKIP|STATUS|TEST:<seconds> (a short focus round).
void pomoCommand(Context&, const String& arg) {
  if (arg == "START")
    pomodoro::start();
  else if (arg == "PAUSE")
    pomodoro::pause();
  else if (arg == "RESUME")
    pomodoro::resume();
  else if (arg == "STOP")
    pomodoro::stop();
  else if (arg == "SKIP")
    pomodoro::skip();
  else if (arg.startsWith("TEST:"))
    pomodoro::startTest(static_cast<uint32_t>(std::max(1L, arg.substring(5).toInt())));
  else if (arg != "STATUS") {
    logSerial.println("ERR:POMO START|PAUSE|RESUME|STOP|SKIP|STATUS|TEST:<seconds>");
    return;
  }
  const auto s = pomodoro::snapshot();
  logSerial.printf("POMO phase=%u timed=%u remaining=%u length=%u rounds=%u/%u today=%u\n",
                   static_cast<unsigned>(s.phase), static_cast<unsigned>(s.timed), static_cast<unsigned>(s.remaining),
                   static_cast<unsigned>(s.length), static_cast<unsigned>(s.rounds),
                   static_cast<unsigned>(s.roundsPerCycle), static_cast<unsigned>(s.today));
}

// WEATHER:REFRESH (a user refresh: resumes a paused Wi-Fi search) | WEATHER:DUMP (status and the cached cities).
void weatherCommand(Context&, const String& arg) {
  if (arg == "REFRESH") {
    logSerial.println(weather::refresh(true) ? "OK:WEATHER:REFRESH" : "ERR:WEATHER busy or no worker");
  } else if (arg == "DUMP") {
    weather::dump();
  } else {
    logSerial.println("ERR:WEATHER REFRESH|DUMP");
  }
}

void button(Context&, const String& arg) {
  static constexpr struct {
    const char* name;
    MappedInputManager::Button button;
  } kButtons[] = {
      {"CONFIRM", MappedInputManager::Button::Confirm}, {"BACK", MappedInputManager::Button::Back},
      {"UP", MappedInputManager::Button::Up},           {"DOWN", MappedInputManager::Button::Down},
      {"LEFT", MappedInputManager::Button::Left},       {"RIGHT", MappedInputManager::Button::Right},
  };
  String name = arg;
  name.trim();
  MappedInputManager::Button b = MappedInputManager::Button::Confirm;  // unknown names press Confirm
  for (const auto& entry : kButtons) {
    if (name == entry.name) {
      b = entry.button;
      break;
    }
  }
  MappedInputManager::injectButtonPress(b);
  MappedInputManager::injectButtonRelease(b);
  logSerial.printf("OK:BTN:%s\n", name.c_str());
}

// --- Shelf --------------------------------------------------------------------

// WEREAD:PROGRESS:<bookId> -- this device's position, the reading record's
// times and the cached cloud position of one 微信读书 book.
void wereadProgress(Context&, const String& arg) {
  std::string id;
  if (!validBookIdArg(arg, id)) {
    logSerial.println("ERR:BAD_BOOK_ID");
    return;
  }
  uint8_t data[10] = {};
  int size = 0;
  if (auto epub = makeUniqueNoThrow<Epub>(WeReadStore::bookDirectory(id.c_str()) + "/reader.bobo", sdpaths::kDataDir)) {
    const std::string progress = epub->getCachePath() + "/progress.bin";
    bobo::storage::File file;
    if (bobo::storage::exists(progress.c_str()) && bobo::storage::openFileForRead("SER", progress, file))
      size = file.read(data, sizeof(data));
  }
  uint32_t offset = 0;
  if (size == 10) memcpy(&offset, data + 6, sizeof(offset));
  logSerial.printf("WEREAD_PROGRESS:%s:progress.bin bytes=%d spine=%u page=%u offset=%u\n", id.c_str(), size,
                   unsigned(data[0] | data[1] << 8), unsigned(data[2] | data[3] << 8), unsigned(offset));
  float local = 0, cloud = 0;
  const bool hasLocal = WeReadStore::loadLocalProgress(id.c_str(), local);
  const bool hasCloud = WeReadStore::loadInitialProgress(id.c_str(), cloud);
  logSerial.printf("WEREAD_PROGRESS:%s:permille local=%d cloud=%d\n", id.c_str(),
                   hasLocal ? int(local * 1000 + 0.5f) : -1, hasCloud ? int(cloud * 1000 + 0.5f) : -1);
  WeReadStore::CloudPosition cached;
  if (WeReadStore::findCloudPosition(id.c_str(), cached))
    logSerial.printf("WEREAD_PROGRESS:%s:cloud chapter=%u idx=%u offset=%u percent=%u updated=%u fetched=%u fresh=%d\n",
                     id.c_str(), unsigned(cached.chapterUid), unsigned(cached.chapterIndex),
                     unsigned(cached.chapterOffset), unsigned(cached.percent), unsigned(cached.updatedAt),
                     unsigned(cached.fetchedAt), WeReadStore::cloudPositionFresh(cached) ? 1 : 0);
  else
    logSerial.printf("WEREAD_PROGRESS:%s:cloud none\n", id.c_str());
  logSerial.printf("WEREAD_PROGRESS:%s:serverNow=%u readerOpen=%d moved=%d\n", id.c_str(),
                   unsigned(WeReadStore::serverNow()), WeReadReadingSync::activeBook() ? 1 : 0,
                   WeReadReadingSync::movedSinceOpen() ? 1 : 0);
  // The reading record (RDSYNC lines): sequence, localChanged, seen, held.
  WeReadReadingSync::inspectRecord(id.c_str());
}

// WEREAD:KEY -- whether a Skill key from 2.3 or older still waits on the device (never
// the key itself) and how long a refused move holds its background tries (hold, s).
// WEREAD:KEY_TEST plants an always-invalid one to try the move page; it refuses while a
// key waits (that may be the user's real one).
void wereadKey(Context&, const String& arg) {
  if (arg == "_TEST") {
    if (SETTINGS.wereadLegacyKey[0]) {
      logSerial.printf("WEREAD_KEY: refused, a key already waits on the device\n");
      return;
    }
    snprintf(SETTINGS.wereadLegacyKey, sizeof(SETTINGS.wereadLegacyKey), "%s", "wrk-bobo-selftest-invalid");
    SETTINGS.wereadKeyMove = 0;
    SETTINGS.wereadKeyRetryAt = 0;
    SETTINGS.saveToFile();
  }
  const long long left = static_cast<long long>(SETTINGS.wereadKeyRetryAt) - static_cast<long long>(time(nullptr));
  logSerial.printf("WEREAD_KEY: waiting=%d move=%u bound=%d hold=%llds\n", SETTINGS.wereadLegacyKey[0] != 0,
                   static_cast<unsigned>(SETTINGS.wereadKeyMove), bobocloud::status().bound ? 1 : 0,
                   SETTINGS.wereadKeyRetryAt && left > 0 ? left : 0LL);
}

// WEREAD:CLOUD_CHECK -- compare the open book with the cloud on the next sync run.
void wereadCloudCheck(Context&, const String&) {
  WeReadReadingSync::requestCloudCheck();
  logSerial.println("OK:WEREAD_CLOUD_CHECK");
}

// READER:FONT:<family> selects the reader font (the next book open loads it);
// READER:COLD:<path> drops one book's layout caches (book.bin, sections, html), keeping its position.
void readerCommand(Context&, const String& arg) {
  if (arg.startsWith("FONT:")) {
    snprintf(SETTINGS.sdFontFamilyName, sizeof(SETTINGS.sdFontFamilyName), "%s", arg.substring(5).c_str());
    SETTINGS.saveToFile();
    logSerial.printf("OK:READER_FONT %s\n", SETTINGS.sdFontFamilyName);
  } else if (arg.startsWith("COLD:")) {
    const std::string path = arg.substring(5).c_str();
    logSerial.printf("%s:READER_COLD %s\n", reading::clearBookLayoutCache(path) ? "OK" : "ERR", path.c_str());
  } else {
    logSerial.println("ERR:READER FONT:<family>|COLD:<path>");
  }
}

// BOBOREAD:SCAN / BOBOREAD:LIST -- the BoBo阅读 index.
void boboReadCommand(Context&, const String& arg) {
  if (arg == "SCAN") {
    logSerial.println(reading::LibraryScanner::instance().start() ? "OK:BOBOREAD_SCAN" : "ERR:BOBOREAD_SCAN_BUSY");
    return;
  }
  if (arg != "LIST") {
    if (!boboread::serialCommand(arg.c_str()))
      logSerial.println("ERR:BOBOREAD_USAGE SCAN|LIST|STATUS|HOME|LIBRARY|SETTINGS|BROWSE:<dir>|OPEN:<path>|DETAIL:<path>");
    return;
  }
  std::lock_guard<std::mutex> lock(library::libraryFileMutex());
  library::LibraryIndexFile index;
  if (!bobo::storage::exists(library::libraryIndexPath()) || !index.open(library::libraryIndexPath())) {
    logSerial.println("ERR:BOBOREAD_NO_INDEX");
    return;
  }
  logSerial.printf("BOBOREAD_COUNT:%u folders=%u scanning=%d\n", unsigned(index.bookCount()),
                   unsigned(index.folderCount()), reading::LibraryScanner::instance().busy() ? 1 : 0);
  library::ClixRecord record;
  std::string path, title;
  for (uint16_t i = 0; i < index.bookCount() && i < 200; ++i) {
    if (!index.readRecord(i, record) || !index.readPath(record, path)) continue;
    if (!index.readTitle(record, title)) title.clear();
    logSerial.printf("BOBOREAD_BOOK:%u:%s:%s\n", unsigned(i), title.c_str(), path.c_str());
  }
}

void goBoBoRead(Context&, const String&) { activityManager.goToBoBoRead(); }

void listShelf(Context&, const String&) {
  WeReadShelfIndex shelfIndex;
  if (!shelfIndex.refresh()) {
    logSerial.println("ERR:SHELF_NOT_FOUND");
    return;
  }
  const uint32_t count = shelfIndex.size(WeReadShelfIndex::Bucket::Books);
  logSerial.printf("SHELF_COUNT:%u\n", (unsigned)count);
  WeReadStore::ShelfRecord rec;
  for (uint32_t i = 0; i < count; ++i) {
    if (shelfIndex.read(WeReadShelfIndex::Bucket::Books, i, rec)) {
      const bool downloaded = WeReadStore::isBookComplete(rec.bookId);
      logSerial.printf("BOOK:%u:id=%s:title=%s:author=%s:downloaded=%d:progress=%u\n", (unsigned)i, rec.bookId,
                       rec.title, rec.author, downloaded ? 1 : 0, (unsigned)rec.progressPerMille);
    }
  }
  shelfIndex.close();
}

// Opens the shelf book at index `arg` in a WeReadBookActivity, optionally
// queueing a download, and reports `OK:<verb>:<index>:<title>`.
void openShelfBook(Context& ctx, const String& arg, const char* verb, bool queueDownload,
                   WeReadClient::DownloadOptions::ChapterScope scope) {
  const int idx = arg.toInt();
  WeReadShelfIndex shelfIndex;
  if (!shelfIndex.refresh()) {
    logSerial.println("ERR:SHELF_NOT_FOUND");
    return;
  }
  WeReadStore::ShelfRecord rec;
  if (shelfIndex.read(WeReadShelfIndex::Bucket::Books, idx, rec)) {
    auto bookAct = std::make_unique<WeReadBookActivity>(ctx.renderer, ctx.input, rec);
    if (queueDownload) bookAct->queueDownload(scope);
    activityManager.pushActivity(std::move(bookAct));
    logSerial.printf("OK:%s:%d:%s\n", verb, idx, rec.title);
  } else {
    logSerial.printf("ERR:INDEX_OUT_OF_BOUNDS:%d\n", idx);
  }
  shelfIndex.close();
}

void openShelf(Context& ctx, const String& arg) {
  openShelfBook(ctx, arg, "OPEN_SHELF_BOOK", false, WeReadClient::DownloadOptions::ChapterScope::WholeBook);
}

void downloadBook(Context& ctx, const String& arg) {
  openShelfBook(ctx, arg, "DOWNLOAD_BOOK", true, WeReadClient::DownloadOptions::ChapterScope::WholeBook);
}

void onlineRead(Context& ctx, const String& arg) {
  openShelfBook(ctx, arg, "ONLINE_READ", true, WeReadClient::DownloadOptions::ChapterScope::OnlineRead);
}

// -----------------------------------------------------------------------------

// POSTER:SYNC | LIST | RELOAD | CLEANUP | CLEAR | APPLY:<id|/path.bmp> | LOCK:<id|/path.bmp> | SLEEPPREVIEW
// 画报. RELOAD rescans /.bobo/poster after files were dropped in. SLEEPPREVIEW
// draws what the lock screen would be now (the app in front counts) without
// sleeping; SCREENSHOT_GRAY captures it, a long Back leaves it.
void posterCommand(Context& ctx, const String& arg) {
  auto refOf = [](const String& value) {
    return value.startsWith("/") ? poster::Ref::image(value.c_str()) : poster::Ref::poster(value.c_str());
  };
  if (arg == "SYNC") {
    if (!poster::sync::start(true))
      logSerial.println("ERR:POSTER_SYNC_BUSY");  // a pull is running
    else
      logSerial.println(poster::sync::busy() ? "OK:POSTER_SYNC" : "OK:POSTER_SYNC_QUEUED (starts when RAM allows)");
  } else if (arg == "LIST") {
    poster::dump();
  } else if (arg == "RELOAD") {
    poster::reload();
    poster::dump();
  } else if (arg == "CLEANUP") {
    logSerial.printf("OK:POSTER_CLEANUP removed=%d\n", poster::cleanup(false));
  } else if (arg == "CLEAR") {
    poster::clearAll();
    logSerial.println("OK:POSTER_CLEAR");
  } else if (arg.startsWith("APPLY:")) {
    logSerial.println(poster::apply(refOf(arg.substring(6)), 0) ? "OK:POSTER_APPLY" : "ERR:POSTER_APPLY");
  } else if (arg.startsWith("LOCK:")) {
    logSerial.println(poster::lock(refOf(arg.substring(5)), poster::kForever) ? "OK:POSTER_LOCK" : "ERR:POSTER_LOCK");
  } else if (arg == "SLEEPPREVIEW") {
    poster::planSleep(activityManager.lockScreen(), false);
    pushPreview<SleepActivity>(ctx);
    logSerial.println("OK:POSTER_SLEEPPREVIEW");
  } else {
    logSerial.println("ERR:POSTER SYNC|LIST|RELOAD|CLEANUP|CLEAR|APPLY:<id|/path>|LOCK:<id|/path>|SLEEPPREVIEW");
  }
}

// CAM:PROMPT:<name> / CAM:PAGE:<name>: the capsule photo prompt or the photo page for a
// recording name (or a capsule id), without recording (CAM:FAKE:on: no hardware).
void camPrompt(Context& ctx, const String& arg) {
  activityManager.pushActivity(std::make_unique<CapsuleRecordActivity>(ctx.renderer, ctx.input, std::string(arg.c_str())));
  logSerial.println("OK:CAM_PROMPT");
}

void camPage(Context& ctx, const String& arg) {
  activityManager.pushActivity(std::make_unique<CapsulePhotoActivity>(ctx.renderer, ctx.input, std::string(arg.c_str())));
  logSerial.println("OK:CAM_PAGE");
}

// GO_MOMENTS: 瞬间's list. MOMENTS:OPEN:<id> opens a moment; FAKE, PHOTO:<id>,
// VOICE:<id>:<seconds>, SEND:<id> and LIST are moments::serialCommand's.
void goMoments(Context& ctx, const String&) {
  activityManager.pushActivity(std::make_unique<MomentsActivity>(ctx.renderer, ctx.input));
  logSerial.println("OK:GO_MOMENTS");
}

void momentsCommand(Context& ctx, const String& arg) {
  if (arg.startsWith("OPEN:")) {
    activityManager.pushActivity(std::make_unique<MomentActivity>(ctx.renderer, ctx.input, std::string(arg.c_str() + 5)));
    logSerial.println("OK:MOMENTS_OPEN");
    return;
  }
  moments::serialCommand(arg.c_str());
}

using Job = WeReadBackground::Job;
constexpr BackgroundCommand kBackgroundCommands[] = {
    {"READ_SYNC_CHECK:", true, Job::ReadSyncProbe, 1},
    {"READ_SYNC_PROBE:", true, Job::ReadSyncProbe, 0},
    {"SYNC_READBACK:", true, Job::CompatibilityProbe, 3},
    {"SYNC_PREPARE:", true, Job::CompatibilityProbe, 4},
    {"SYNC_VERIFY_MINUTE:", true, Job::CompatibilityProbe, 5},
    {"SYNC_COMPAT_VERIFY:", true, Job::CompatibilityProbe, 2},
    {"SYNC_COMPAT_CHECK:", true, Job::CompatibilityProbe, 1},
    {"SYNC_COMPAT_PROBE:", true, Job::CompatibilityProbe, 0},
    {"SKILL_CAPABILITIES", false, Job::Capabilities, 0},
    {"SYNC_POSITIONS", false, Job::ReadingSync, 1},
    {"NATIVE_PROGRESS:", true, Job::NativeProgressProbe, 0},
    {"ADD_CLOUD_BOOK:", true, Job::AddToShelf, 0},
};

constexpr Command kCommands[] = {
    {"SCREENSHOT_GRAY", false, screenshotGray},
    {"SCREENSHOT", false, screenshot},
    {"BOOK_TOC:", true, bookToc, true},
    {"BOOK_MANIFEST:", true, bookManifest, true},
    {"SKILL_VALIDATE", false, skillValidate, true},
    {"SET_BOBO_WALLPAPER", false, setBoboWallpaper},
    {"PREVIEW_BOOT", false, previewBoot},
    {"PREVIEW_SLEEP", false, previewSleep},
    {"EPD_SLEEP_TEST", false, epdSleepTest},
    {"EPD_STRESS:", true, epdStress},
    {"READING_DETAIL:", true, readingDetail, true},
    {"COMMUNITY_PROBE:", true, communityProbe, true},
    {"CACHE_DOWNLOAD:", true, cacheDownload, true},
    {"CACHE_STATUS:", true, cacheStatus, true},
    {"RESTORE_READER_PROGRESS:", true, restoreReaderProgress, true},
    {"CRASH_REPORT", false, crashReport},
    {"KEEP_AWAKE", false, keepAwake},
    {"FONT_STATUS", false, fontStatus},
    {"TEXT_PROBE:", true, textProbe},
    {"GO_TRANSFER", false, goTransfer},
    {"GO_USB_DRIVE", false, goUsbDrive},
#if BOBO_PET_HOME  // 2.6: no pet page (pet/PetHome.h)
    {"GO_PET", false, [](Context& ctx, const String&) {
       logSerial.println(pet::openPage(ctx.renderer, ctx.input) ? "OK:GO_PET" : "ERR:pet");
     }},
#endif
    // debug/R6DevCommands.cpp: physical AI key, pet events, same-owner check-in.
    {"AIKEY:", true, [](Context&, const String& arg) { r6dev::aiKey(arg.c_str()); }},
    {"PET:", true, [](Context&, const String& arg) { r6dev::pet(arg.c_str()); }},
    {"CHECKIN_TOUCH", false, [](Context&, const String&) { r6dev::checkinTouch(); }},
    {"TIME_SEED:", true, [](Context&, const String& arg) { r6dev::timeSeed(arg.c_str()); }},
    {"GO_AI:", true, [](Context& ctx, const String& arg) { r6dev::goAi(arg.c_str(), ctx.renderer, ctx.input); }},
    {"GO_VCOM", false, [](Context& ctx, const String&) { r6dev::goVcom(ctx.renderer, ctx.input); }},
    {"DEVICE_IP", false, deviceIp},
    {"READING_STATUS", false, readingStatus, true},
    {"SYNC_PENDING", false, syncPending, true},
    {"BENCH_CHAPTER:", true, benchChapter, true},
    {"NET_PROBE", true, netProbe},
    {"WIFI_OFF", false, wifiOff},
    {"VOICE:", true, voiceCommand},
    {"BT:", true, [](Context&, const String& arg) { bt::serialCommand(arg.c_str()); }},
    {"PWR:", true, [](Context& ctx, const String& arg) { power::serialCommand(arg.c_str(), ctx.renderer, ctx.input); }},
    {"CAM:PROMPT:", true, camPrompt},
    {"CAM:PAGE:", true, camPage},
    {"CAM:", true, [](Context&, const String& arg) { camera::serialCommand(arg.c_str()); }},
    {"FACTORY:", true, [](Context&, const String& arg) { factory::serialCommand(arg.c_str()); }},
    {"MOMENTS:", true, momentsCommand},
    {"GO_MOMENTS", false, goMoments},
    {"CELL:", true, cellCommand},
    {"GO_BT:", true, goBluetooth},
    {"NP:", true, nowPlayingCommand},
    {"CC:", true, controlCenterCommand},
    {"WIFI_PROTO:", true, wifiProto},
    {"WIFI_PS:", true, wifiPowerSave},
    {"WIFI_KNOB", true, wifiKnob},
    {"OTA_RELEASE:", true, otaRelease},
    {"NETWORK_STATUS", false, networkStatus},
    {"MEM:RECLAIM", false, memReclaim},
    {"MEM", false, memReport},
    {"MEMINFO", true, memInfo},
    {"MTRACE", false, mallocTrace},
#if CROSSPOINT_VECTOR_FONTS
    {"FONTBENCH", true, fontBench},
#endif
    {"TASKS", false, taskReport},
    {"CPU:", true, cpuCommand},
#if FREEINK_DRIVER_EPDIY
#if CROSSPOINT_VECTOR_FONTS
    {"GO_FONTS", false, goFonts},
#endif
#endif
    {"REBOOT", false, reboot},
    {"GO_HOME", false, goHome},
    {"GO_GUIDE", false, goGuide},
    {"GUIDE:", true, guideCommand},
    {"BRAND:", true, brandCommand},
    {"GO_ABILITIES", false, goAbilities},
    {"GO_SETTINGS:", true, goSettings},
    {"GO_SETTINGS", false, goSettings},
    {"NATIVE_ARCHIVE:", true, nativeArchive, true},
    {"GO_SHELF", false, goShelf},
    {"GO_ME", false, goMe},
    {"ME_SETTINGS", false, meSettings},
    {"GO_APPS", false, goApps},
    {"APPS:", true, appsCommand},
    {"MCP:", true, mcpCommand},
    {"REAUTH_WEREAD", false, reauthWeRead, true},
    {"GO_ACCOUNT", false, goAccount, true},
    {"GO_BOBO", false, goBoBo},
    {"WEREAD_SIGNOUT", false, wereadSignOut, true},
    {"SET_LANG:", true, setLanguage},
    {"LONG_TAP:", true, longTap},
    {"TAP:", true, tap},
    {"SWIPE:", true, swipe},
    {"POMO:", true, pomoCommand},
    {"POSTER:", true, posterCommand},
    {"WEATHER:", true, weatherCommand},
    {"BTN:", true, button},
    {"WEREAD:PROGRESS:", true, wereadProgress, true},
    {"WEREAD:CLOUD_CHECK", false, wereadCloudCheck, true},
    {"WEREAD:KEY", true, wereadKey, true},
    {"BOBOREAD:", true, boboReadCommand},
    {"READER:", true, readerCommand},
    // KOSYNC:STATUS / KOSYNC:PULL:<path> / KOSYNC:PUSH:<path> -- KOReader sync for a local book.
    {"KOSYNC:", true, [](Context&, const String& arg) { kosync::serialCommand(arg.c_str()); }},
    {"GO_BOBOREAD", false, goBoBoRead},
    {"LIST_SHELF", false, listShelf, true},
    {"OPEN_SHELF_BOOK:", true, openShelf, true},
    {"DOWNLOAD_BOOK:", true, downloadBook, true},
    {"ONLINE_READ:", true, onlineRead, true},
};

// Returns where the argument starts when `cmd` matches `name`, or -1.
int match(const char* cmd, const char* name, bool prefix) {
  const size_t len = strlen(name);
  if (prefix) return strncmp(cmd, name, len) == 0 ? static_cast<int>(len) : -1;
  return strcmp(cmd, name) == 0 ? static_cast<int>(len) : -1;
}

}  // namespace

bool handle(const char* line, GfxRenderer& renderer, MappedInputManager& mappedInput) {
  String cmd(line);
  Context ctx{renderer, mappedInput,
              cmd.startsWith("TAP:") || cmd.startsWith("SWIPE:") || cmd.startsWith("BTN:") || cmd.startsWith("GO_")};
  cmd.trim();

  for (const auto& command : kBackgroundCommands) {
    const int at = match(cmd.c_str(), command.name, command.prefix);
    if (at < 0) continue;
    if (!weread::installed()) {
      logSerial.println("ERR:weread_not_installed");
      return ctx.userActivity;
    }
    WeReadBackground::instance().start(command.job, cmd.c_str() + at, command.cursor);
    return ctx.userActivity;
  }
  for (const auto& command : kCommands) {
    const int at = match(cmd.c_str(), command.name, command.prefix);
    if (at < 0) continue;
    if (command.requiresWeRead && !weread::installed()) {
      logSerial.println("ERR:weread_not_installed");
      return ctx.userActivity;
    }
    command.run(ctx, command.prefix ? cmd.substring(at) : String());
    return ctx.userActivity;
  }
  logSerial.print("ERR:unknown\n");
  return ctx.userActivity;
}

}  // namespace serialcommands

#endif  // BOBO_DEV_TOOLS
