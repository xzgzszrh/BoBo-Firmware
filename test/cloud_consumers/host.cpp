#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include <bobo/net_https.h>
#include <CryptoPsa.h>  // test/font_usb/stubs: never accepts a digest
#include "apps/AppStore.h"
#include "fonts/FontSource.h"

// Scripted HAL: record each URL and the headers actually sent. Simulate a 401
// so the anonymous retry is also checked. No sockets or storage are used.
using namespace bobo::net::https;
struct Sent { std::string url; std::vector<Header> headers; };
std::vector<Sent> sent;
int tokens = 0, filesOpened = 0, firmwareApps = 0;
bool bobo::net::https::request(const char*, const std::string& url, const std::vector<Header>& headers,
                              const std::string&, size_t, int, Response& out) {
  sent.push_back({url, headers});
  out.status = sent.size() == 1 ? 401 : 200;
  return true;
}
bool bobo::net::https::stream(const char*, const std::string& url, const std::vector<Header>& headers,
                             const std::string&, int, const DataFn&, const HeaderFn&, int& status) {
  sent.push_back({url, headers});
  status = 404;
  return true;
}
namespace bobocloud { std::string authorization() { ++tokens; return "Bearer sample"; } }
namespace bobo::mem {
void* alloc(size_t size, uint32_t) { return std::malloc(size); }
void free(void* ptr) { std::free(ptr); }
}
namespace bobo::storage {
struct File { void close() {} size_t write(const uint8_t*, size_t n) { return n; } };
bool openFileForWrite(const char*, const std::string&, File&) { ++filesOpened; return true; }
}
namespace board_tag { const char* boardName() { return "sample"; } size_t boardNameLen() { return 6; } }
namespace apps {
namespace arch { constexpr char kId[] = "sample"; }
constexpr int kApiLevel = 8, kTimeoutMs = 1, kCatalogCap = 1024;
struct CatalogLimits { int api = 0, build = 0; };
struct JsonVariantConst {};
struct JsonDocument { explicit JsonDocument(int) {} template <class T> T as() const { return {}; } };
using DeserializationError = bool;
int psramJson() { return 0; }
bool deserializeJson(JsonDocument&, const std::string&) { return false; }
void parseCatalog(JsonVariantConst, CatalogLimits, StoreListing&) {}
void appendFirmwareApp(StoreListing&) { ++firmwareApps; }
#define tr(id) #id
#define LOG_INF(...) (void)0
#define LOG_ERR(...) (void)0
#include "catalog.inc"
#include "download.inc"
}

// Production manifest admission, with a counting worker launcher instead of TLS.
#include "fonts/FontCatalog.h"
int spawns = 0, releases = 0, removes = 0;
class GfxRenderer {
 public:
  GfxRenderer* getFontCacheManager() { return this; }
  void releaseSdFontCaches() { ++releases; }
};
namespace bobo::os {
enum class Core { Background };
struct Spec { const char* name; unsigned stack, priority; Core core; };
bool spawn(Spec, void (*)(void*), void*) { ++spawns; return true; }
}
namespace bobo::time { uint32_t millis() { return 1; } }
namespace bobo::storage { void remove(const char*) { ++removes; } }
constexpr char kManifestTmp[] = "sample.tmp";
constexpr int kFetchStack = 12000;
enum class FetchPhase { Idle, Running };
enum class FetchOutcome { None };
std::atomic<uint8_t> s_fetchPhase{0}, s_fetchOutcome{0};
std::atomic<bool> s_fetchCancel{false};
uint32_t s_fetchStartMs, s_fetchTicket, s_fetchNextTicket = 1;
void fetchWorker(void*) { assert(false); }
FetchPhase fetchPhase() { return FetchPhase::Idle; }
void dropUncollected() {}
bool tlsFloorOk() { return true; }
#include "font-start.inc"

int main(int argc, char** argv) {
  assert(argc == 2);
  const bool on = std::string(argv[1]) == "enabled";
  assert(cloudlinks::enabled == on);
  const std::string origin = BOBO_CLOUD_URL;
  apps::StoreListing listing;
  std::string error;
  assert(apps::fetchCatalog(listing, error));
  assert(firmwareApps == 1 && tokens == int(on) && sent.size() == (on ? 2u : 0u));
  if (on) {
    assert(sent[0].url.find(origin + "/api/store/v2/catalog?board=sample&") == 0 && sent[0].url == sent[1].url);
    assert(sent[0].headers.size() == 2 && sent[0].headers[1].name == "Authorization");
    assert(sent[0].headers[1].value == "Bearer sample" && sent[1].headers.size() == 1);
    assert(sent[1].headers[0].name == "Accept");
  }
  for (const std::string ref : {"/api/pkg?sig=sample", "https://cdn.example.test/app", "//other.test/a",
                                "relative", "http://other.test/a", "https://user@other.test/a", "/a\r\nb"}) {
    sent.clear();
    filesOpened = 0;
    apps::StoreFile file;
    file.url = ref.c_str();
    uint32_t done = 0;
    assert(!apps::download(file, "unused", done, 0, {}));
    if (on && (ref == "/api/pkg?sig=sample" || ref == "https://cdn.example.test/app")) {
      assert(filesOpened == 1 && sent.size() == 1 && sent.front().headers.empty());
      assert(sent.front().url == (ref[0] == '/' ? origin + ref : ref));
    } else {
      assert(filesOpened == 0 && sent.empty());
    }
  }
  for (const std::string path : {"/weather", "/connections?app=sample", "/flash", "/fonts"})
    assert(cloudlinks::endpoint(path) == (on ? origin + path : ""));
  assert(cloudlinks::endpoint("https://other.test").empty() && cloudlinks::endpoint("//other.test").empty());
  const std::string cdn = "https://fonts.example.test/files/";
  assert(fontsource::enabled() == on);
  assert(std::string(fontsource::manifest) == (on ? origin + "/api/fonts/v2/fonts.json" : ""));
  assert(fontsource::unpackBase(fontsource::packBase(cdn)) == (on ? cdn : ""));
  assert(fontsource::unpackBase(cdn).empty());  // legacy, even though absolute HTTPS
  assert(fontsource::unpackBase("https://cloud.example.test:8444\n" + std::string(fontsource::manifest) + "\n" + cdn).empty());
  assert(fontsource::unpackBase(origin + "\nhttps://other.test/fonts.json\n" + cdn).empty());
  assert(fontsource::packBase("http://fonts.example.test/").empty());
  assert(fontsource::packBase("https://fonts.example.test").empty());  // appending a filename would change host
#ifdef FONT_MANIFEST_URL
  assert(std::string(argv[1]) == "offline-override" && std::string(FONT_MANIFEST_URL) == "https://fonts.example.test/list");
#else
  assert(std::string(argv[1]) != "offline-override");
#endif
  GfxRenderer renderer;
  const auto ticket = FontCatalog::startFetch(renderer, error);
  assert((ticket != 0) == on && spawns == int(on) && releases == int(on) && removes == int(on));
  assert(on ? error.empty() : error == "STR_DISABLED");
  std::printf("PASS %s: catalog credentials, anonymous files, UI links, font cache and manifest worker admission\n", argv[1]);
}
