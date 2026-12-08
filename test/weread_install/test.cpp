#include "apps/WeReadInstall.h"
#include "apps/AppRegistry.h"
#include "Card.h"
#include "Services.h"
#include <WeReadStore.h>
#include <SupportEvents.h>
#include <ObfuscationUtils.h>
#include <RecentBooksStore.h>
#include <CrossPointState.h>
#include <iostream>

// Test device codec: authenticate the framing/required fields with the actual session loader,
// without depending on an MCU MAC, any network, or real account material.
namespace support { void record(Event) {} }
namespace obfuscation {
String obfuscateToBase64(const std::string& s) { return String("fixture:" + s); }
std::string deobfuscateFromBase64(const char* s, bool* ok) {
  *ok = std::string_view(s).starts_with("fixture:"); return *ok ? s + 8 : "";
}
}
namespace fs = bobo::storage;
using namespace weread;
static const std::string dir = "/.bobo/apps/weread-skill", dataDir = "/.bobo/weread", pending = "/.bobo/.weread-uninstall";
static const auto pub = "/WeRead/Example-wr9.epub", priv = "/.bobo/weread/wr9/reader.bobo";
static void reset() {
  fs::osfs::remove_all("card"); fs::osfs::create_directory("card"); fs::fail.clear(); fs::mounted = true;
  fake::busy = false; fake::pending = 0; APP_STATE.openEpubPath.clear();
  JsonDocument empty; RECENT_BOOKS.fromJson(empty.as<JsonVariantConst>()); refreshInstalled();
}
static void put(const std::string& p, const std::string& s="x") {
  fs::osfs::create_directories(fs::host(p).parent_path()); std::ofstream(fs::host(p), std::ios::binary) << s;
}
static bool has(const std::string& p) { return fs::exists(p.c_str()); }
static std::string contents(const fs::osfs::path& p) { std::ifstream f(p,std::ios::binary); std::ostringstream s; s<<f.rdbuf(); return s.str(); }
static void epub(const std::string& p) { put(p, contents("book.epub")); }
static void generated(const std::string& p, const char* id) { put(p, contents(std::string(id)+".epub")); }
static void registryCheck(bool enabled) {
  auto& r = apps::registry(); r.invalidate();
  const auto& all = r.list(); const auto n = std::count_if(all.begin(), all.end(), [](const auto& a) {
    return a.id == weread::kPackageId || a.id == "weread";
  });
  assert(n == (enabled ? 1 : 0));
  auto* reader = r.find("weread"); assert(reader == r.find(weread::kPackageId));
  assert(enabled == bool(reader)); if (reader) assert(reader->installed() && reader->hasMcp && !reader->localInstall);
  assert(r.find("boboread") && !r.find("boboread")->installed());
}
static void shelf() {
  WeReadStore::ShelfRecord b; strcpy(b.bookId,"wr9"); strcpy(b.title,"Example");
  assert(WeReadStore::ensureRoot()); assert(WeReadStore::addBookToShelf(b));
}
static void login(bool native = false) {
  WeReadStore::Session s; strcpy(s.vid, "test"); strcpy(s.skey, "synthetic"); assert(WeReadStore::saveSession(s, native));
}
int main(int argc, char** argv) {
  assert(argc == 2); const fs::osfs::path sdk = argv[1];
  reset(); shelf(); put(dataDir + "/disclaimer.accepted"); put(dataDir + "/stats_cache.json", "{}");
  put(dataDir + "/session.bin", "invalid"); put("/WeRead/personal.epub", contents("book.epub"));
  epub(pub); assert(WeReadStore::saveBookPathMapping("wr9", pub));  // local replacement despite exact shelf + map
  put(dataDir + "/wr9/complete.bin", "not a completion record"); epub(priv);
  migrateInstall(); assert(!installed() && !has(dir));
  login(); migrateInstall(); assert(!installed());  // first decision, not a recurrent auto-install

  for (int kind=0; kind<6; ++kind) {
    reset();
    if (kind == 0 || kind == 1) login(kind == 1);
    else if (kind == 2 || kind == 3) put(kind == 2 ? "/weread_session.json" : "/.bobo/weread_session.json", R"({"wr_vid":"test","wr_skey":"synthetic"})");
    else if (kind == 4) { epub(priv); assert(WeReadStore::markBookComplete("wr9", 1, true)); }
    else { generated(pub, "wr9"); }
    migrateInstall(); assert(installed()); registryCheck(true);
    for (auto name : {"app.json", "mcp.json"}) assert(contents(fs::host(dir + '/' + name)) == contents(sdk / name));
    assert(!has(dir + "/.source"));
    auto before = fs::calls; for (int i=0;i<300;++i) assert(installed()); assert(before == fs::calls);
  }
  reset(); login(); fs::fail = "close:/.bobo/apps/.wr-migrate/mcp.json"; migrateInstall();
  assert(!installed() && !has(dir)); fs::fail.clear(); migrateInstall(); assert(installed());
  put(dir+"/state.json", "keep on boot"); migrateInstall(); assert(contents(fs::host(dir+"/state.json"))=="keep on boot");
  for (auto bad : {"{}", "{", R"({"prefix":"weread","tools":[]})"}) {
    put("/stage/app.json", contents(sdk/"app.json")); put("/stage/mcp.json",bad); assert(!validPackageAt("/stage"));
  }
  put("/stage/mcp.json", contents(sdk/"mcp.json")); assert(validPackageAt("/stage"));
  put("/stage/app.json", R"({"id":"weread","mcp":"mcp.json"})"); assert(!validPackageAt("/stage"));

  const std::string local = "/WeRead/Local.epub";
  shelf(); epub(priv); generated(pub, "wr9"); epub(local);
  // Both a matching generated-looking public filename and a real private map can be stale.
  const std::string replaced = "/WeRead/Replaced-wr9.epub";
  epub(replaced); assert(WeReadStore::saveBookPathMapping("wr9", replaced));
  put(sdpaths::epubCacheDir(replaced) + "/progress.bin");
  put("/weread/books/wr9/chapters/Personal.xhtml");
  const std::string gone = dataDir + "/gone/reader.bobo";
  put(sdpaths::epubCacheDir(gone) + "/progress.bin");
  const std::string missing = "/WeRead/Missing-old.epub";
  assert(WeReadStore::saveBookPathMapping("old", missing)); put(sdpaths::epubCacheDir(missing) + "/progress.bin");
  put("/.bobo/apps/normal-app/app.json", R"({"id":"normal-app"})");
  const auto generation = apps::readerInstallGeneration();

  const std::string localCache = sdpaths::epubCacheDir(local), privateCache = sdpaths::epubCacheDir(priv), legacyCache = sdpaths::epubCacheDir(pub);
  for (auto& p : {localCache,privateCache,legacyCache}) put(p+"/progress.bin");
  const std::string orphan = "/WeRead/Old-other.epub"; generated(orphan, "other"); assert(WeReadStore::saveBookPathMapping("other",orphan));
  const std::string thumb = sdpaths::kThumbPrefix + std::to_string(std::hash<std::string>{}(pub)) + ".bmp"; put(thumb);
  for (auto path : {"/Books/local-evil.epub", "/WeRead/../Books/local-evil.epub", "/WeRead/Folder/local-evil.epub", "/WeRead/not-this-id.epub"})
    assert(WeReadStore::saveBookPathMapping("evil",path));
  put("/Books/local-evil.epub"); put("/WeRead/Folder/local-evil.epub"); put("/WeRead/not-this-id.epub");
  put("/.bobo/apps/weread-skill-other/app.json"); put("/.bobo/epub_unrelated/progress.bin"); put("/.bobo/thumbnail-work/in-progress");
  put("/weread_session.json"); put("/.bobo/weread_session.json"); put(dataDir+"/reading/account1/wr9.0"); put(dataDir+"/reading/account2/wr9.1");
  put(sdpaths::kRecentBooksFile, R"({"books":[{"path":"/WeRead/Example-wr9.epub"},{"path":"/WeRead/Local.epub"},{"path":"/.bobo/weread/gone/reader.bobo"}],"unrelated":42})");
  put(sdpaths::kStateFile, R"({"openEpubPath":"/WeRead/Example-wr9.epub","unrelated":23})");
  put(sdpaths::kSettingsFile, R"({"wereadApiKey":"fixture","wereadReadingTimeSync":true,"unrelated":"keep"})");
  assert(APP_STATE.loadFromFile()); assert(RECENT_BOOKS.loadFromFile()); fake::busy=true; fake::pending=8;
  assert(!apps::registry().uninstall(kPackageId) && !installed() && has(pending) && !validPackageAt(dir) && fake::cancelled);
  assert(removalPending());  // the store finishes this before it installs (AppStoreSession::install)
  assert(fake::stops && fake::downloads);
  fake::localCovers = true; const auto prior = fake::cancelled;
  assert(!uninstall() && fake::cancelled == prior && has(pub));
  fake::localCovers = false; fake::busy=false;
  for (auto* count : {&fake::active, &fake::queued, &fake::reserved}) {
    *count = 1; assert(!uninstall() && has(pub) && fake::pending); *count = 0;
  }
  for (auto* flag : {&fake::streamer, &fake::scanning}) {
    *flag = true; assert(!uninstall() && has(pub) && fake::pending); *flag = false;
  }
  fs::fail = "tree:" + legacyCache; assert(!uninstall() && has(dataDir+"/shelf.bin") && has(pub));
  assert(!fake::pending);
  // Simulate power loss between backup and publish: even an ordinary boot load must recover
  // the old state instead of defaulting. Keep unknown fields, not just the known resume path.
  fs::fail = "rename:" + std::string(sdpaths::kStateFile); assert(!uninstall());
  assert(!has(sdpaths::kStateFile) && has(std::string(sdpaths::kStateFile) + ".wr-prev"));
  fs::fail.clear(); APP_STATE.openEpubPath.clear(); assert(APP_STATE.loadFromFile());
  assert(APP_STATE.openEpubPath == pub && contents(fs::host(sdpaths::kStateFile)).find("23") != std::string::npos);
  fs::fail = "remove:" + std::string(sdpaths::kStateFile) + ".wr-prev"; assert(!uninstall());
  assert(APP_STATE.openEpubPath.empty() && has(pub) && has(pending));
  fs::fail = "rename:" + std::string(sdpaths::kSettingsFile); assert(!uninstall());
  assert(has(dir) && (has(sdpaths::kSettingsFile) || has(std::string(sdpaths::kSettingsFile)+".wr-prev")));
  fs::fail = "tree:" + dir; migrateInstall(); assert(!installed() && has(pending));
  fs::fail.clear(); migrateInstall(); assert(!has(dir) && !has(dataDir) && !has(pending));
  assert(!has(pub) && !has(priv) && !has(orphan) && !has(privateCache) && !has(legacyCache) && !has(thumb));
  assert(!has("/weread_session.json") && !has("/.bobo/weread_session.json"));
  for (auto p : {"/Books/local-evil.epub", "/WeRead/Folder/local-evil.epub", "/WeRead/not-this-id.epub", "/.bobo/apps/weread-skill-other/app.json", "/.bobo/epub_unrelated/progress.bin", "/.bobo/thumbnail-work/in-progress"}) assert(has(p));
  assert(has(local) && has(localCache + "/progress.bin")); assert(APP_STATE.openEpubPath.empty());
  assert(RECENT_BOOKS.getCount()==1 && RECENT_BOOKS.getBooks()[0].path==local);
  auto settings = contents(fs::host(sdpaths::kSettingsFile)); assert(settings.find("wereadApiKey")==settings.npos && settings.find("keep")!=settings.npos);
  assert(contents(fs::host(sdpaths::kRecentBooksFile)).find("42")!=std::string::npos);
  assert(has(replaced) && has(sdpaths::epubCacheDir(replaced)+"/progress.bin"));
  assert(has("/weread/books/wr9/chapters/Personal.xhtml") && !has(sdpaths::epubCacheDir(missing)) && !has(sdpaths::epubCacheDir(gone)));
  assert(!WeReadStore::hasCachedSession());
  login(); migrateInstall(); assert(!installed()); registryCheck(false);
  assert(apps::registry().find("normal-app")->installed());
  std::string why;
  put("/stage/app.json", contents(sdk/"app.json")); put("/stage/mcp.json", "{}");
  assert(!apps::installStaged(kPackageId, "/stage", nullptr, why) && !has(dir));
  put("/stage/mcp.json", contents(sdk/"mcp.json"));
  assert(!apps::installStaged(kPackageId, "/stage", nullptr, why, generation) && !has(dir));
  assert(apps::installStaged(kPackageId, "/stage", nullptr, why) && installed());
  registryCheck(true); assert(apps::registry().find("normal-app")->installed());
  // 2.5.5 user flow: uninstall, then 获取 in the store, which (the cloud listing no installable
  // weread-skill) installs the firmware's own copy: staged like a download, the same package checks
  // and swap. Then sign in and a shelf book again; a reboot keeps it.
  assert(!removalPending());
  assert(apps::registry().uninstall(kPackageId) && !installed() && !removalPending()); registryCheck(false);
  migrateInstall(); assert(!installed());  // the uninstall decision stands: no revival at boot
  assert(std::string_view(bundledAppJson()).find("\"weread-skill\"") != std::string_view::npos);
  const std::string staging = "/.bobo/apps/.new-weread-skill";
  assert(stageBundled(staging) && validPackageAt(staging));
  assert(contents(fs::host(staging + "/app.json")).size() + contents(fs::host(staging + "/mcp.json")).size() == bundledSize());
  assert(apps::installStaged(kPackageId, staging, nullptr, why) && installed() && has(dir));
  registryCheck(true); assert(apps::registry().find("normal-app")->installed());
  login(); assert(WeReadStore::hasCachedSession()); shelf();
  migrateInstall(); assert(installed());
  // A half-finished uninstall blocks the built-in install too, until it is finished.
  fake::busy = true; assert(!apps::registry().uninstall(kPackageId) && removalPending());
  assert(stageBundled(staging) && !validPackageAt(staging) && !apps::installStaged(kPackageId, staging, nullptr, why));
  fake::busy = false; assert(apps::registry().uninstall(kPackageId) && !removalPending());
  assert(stageBundled(staging) && apps::installStaged(kPackageId, staging, nullptr, why) && installed());
  // A committed update can leave its backup if removing it fails (or power is lost).
  const std::string backup = "/.bobo/apps/.old1-weread-skill", ready = "/.bobo/apps/.ready-weread-skill";
  put(dir + "/state.json", "old account state");
  put("/.bobo/apps/.old1-weread-skill-other/user/keep");
  fs::fail = "tree:" + backup;
  assert(stageBundled(staging) && apps::installStaged(kPackageId, staging, nullptr, why));
  assert(has(backup) && has(dir + "/state.json"));
  assert(!apps::registry().uninstall(kPackageId) && removalPending());
  fs::fail.clear(); put(ready + "/user/from-interrupted-swap");
  migrateInstall();  // resume the confirmed uninstall, never the superseded swap
  assert(!has(ready) && !has(backup) && !has(dir) && !removalPending());
  assert(has("/.bobo/apps/.old1-weread-skill-other/user/keep"));
  assert(stageBundled(staging) && apps::installStaged(kPackageId, staging, nullptr, why));
  assert(installed() && !has(dir + "/state.json") && !has(dir + "/user"));
  fs::mounted=false; assert(!uninstall()); std::cout << "WeRead lifecycle, package, ownership and retry checks passed\n";
}
