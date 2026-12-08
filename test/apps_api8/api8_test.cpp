// Host regressions for the API 8 app platform: permission
// names and the device's off table, the install rules of app.json, reading-engine choice and
// dispatch, 最近阅读's JSON and app entries, and ButtonService's key lending.
#include <ArduinoJson.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "RecentBooksCore.h"
#include "apps/AppPermissions.h"
#include "apps/ReaderEngines.h"
#include "services/ButtonService.h"

namespace {

using namespace apps;

JsonDocument parse(const char* text) {
  JsonDocument doc;
  const auto err = deserializeJson(doc, text);
  assert(!err);
  return doc;
}

bool manifestOk(const char* text, std::string* whyOut = nullptr) {
  JsonDocument doc = parse(text);
  std::string why;
  const bool ok = manifest::check(doc, why);
  if (whyOut) *whyOut = why;
  return ok;
}

// ---- permissions ----------------------------------------------------------------------------

void permissionNames() {
  assert(perms::bitFor("buttons") == perms::kButtons);
  assert(perms::bitFor("reader.engine") == perms::kReaderEngine);
  assert(perms::bitFor("reading.stats") == perms::kReadingStats);
  assert(perms::bitFor("home.books") == perms::kHomeBooks);
  assert(perms::bitFor("reader") == perms::kReaderOpen);  // API 7 draft alias
  assert(perms::bitFor("network") == 0);
  assert(!strcmp(perms::name(perms::kHomeBooks), "home.books"));
  // Shape decides name vs free text.
  assert(perms::looksLikeName("reading.stats"));
  assert(perms::looksLikeName("x-y_z.1"));
  assert(!perms::looksLikeName("网络：访问 api.example.com"));
  assert(!perms::looksLikeName("Network access"));
  assert(!perms::looksLikeName("reader engine"));
  assert(!perms::looksLikeName("1buttons"));
  assert(!perms::looksLikeName("abcdefghijklmnopqrstuvwxyz0123456789"));  // > 32 bytes
  const char* entries[] = {"buttons", "网络：经 BoBo 云端访问 example.com", "home.books", "tele.port", ""};
  perms::Declared d;
  perms::classify(entries, 5, d);
  assert(d.mask == (perms::kButtons | perms::kHomeBooks));
  assert(d.unknown.size() == 1 && d.unknown[0] == "tele.port");
  assert(d.text.size() == 1);
  std::string why;
  assert(perms::acceptable(d, 7, why));    // API 1..7: ignored
  assert(!perms::acceptable(d, 8, why));   // API 8: refused, with the name
  assert(why.find("tele.port") != std::string::npos);
  // Lua API 7 object form.
  JsonDocument objs = parse(R"({"permissions":[{"name":"haptic"},"alarm"]})");
  perms::classify(objs["permissions"], d);
  assert(d.mask == (perms::kHaptic | perms::kAlarm) && d.unknown.empty());
  std::puts("PASS permissions/names");
}

void offTable() {
  perms::OffTable t;
  assert(t.off("a.b") == 0);
  assert(t.set("a.b", perms::kButtons | perms::kHomeBooks));
  assert(!t.set("a.b", perms::kButtons | perms::kHomeBooks));  // no change
  assert(t.set("c", perms::kReadingStats));
  JsonDocument doc;
  t.toJson(doc);
  std::string text;
  serializeJson(doc, text);
  assert(text.find("\"v\":1") != std::string::npos && text.find("home.books") != std::string::npos);
  perms::OffTable back;
  assert(back.fromJson(doc));
  assert(back.off("a.b") == (perms::kButtons | perms::kHomeBooks) && back.off("c") == perms::kReadingStats);
  // Switching everything back on drops the entry.
  assert(back.set("c", 0) && back.size() == 1);
  // Unknown names in the file are ignored; a wrong version or shape reads as empty.
  JsonDocument odd = parse(R"({"v":1,"apps":{"x":{"off":["buttons","warp.drive"]}}})");
  assert(back.fromJson(odd) && back.off("x") == perms::kButtons);
  JsonDocument v2 = parse(R"({"v":2,"apps":{"x":{"off":["buttons"]}}})");
  assert(!back.fromJson(v2) && back.size() == 0);
  JsonDocument junk = parse(R"([1,2,3])");
  assert(!back.fromJson(junk) && back.size() == 0);
  // The effective set: declared minus switched off (an upgrade that declares more keeps the off set).
  assert(perms::effective(perms::kButtons | perms::kHomeBooks, perms::kHomeBooks) == perms::kButtons);
  assert(perms::effective(perms::kButtons | perms::kHomeBooks | perms::kReadingStats, perms::kHomeBooks) ==
         (perms::kButtons | perms::kReadingStats));
  std::puts("PASS permissions/store");
}

void manifestRules() {
  std::string why;
  assert(manifestOk(R"({"id":"a1","api":7,"permissions":["anything.unknown","自由文字"]})"));
  assert(!manifestOk(R"({"id":"a1","api":8,"permissions":["anything.unknown"]})", &why));
  assert(why == "unknown permission \"anything.unknown\"");
  assert(manifestOk(R"({"id":"a1","api":8,"permissions":["buttons","网络：访问 x.com"]})"));
  // Reader block.
  assert(manifestOk(R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":{"formats":["cbz","zip"],"name":"极速漫画"}})"));
  assert(!manifestOk(R"({"id":"c","api":8,"permissions":[],"reader":{"formats":["cbz"]}})", &why));
  assert(why.find("reader.engine") != std::string::npos);
  assert(!manifestOk(R"({"id":"c","api":7,"permissions":["reader.engine"],"reader":{"formats":["cbz"]}})", &why));
  assert(why.find("api") != std::string::npos);
  assert(!manifestOk(R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":{"formats":["exe"]}})", &why));
  assert(why.find("exe") != std::string::npos);
  assert(!manifestOk(R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":{"formats":[]}})"));
  assert(!manifestOk(R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":{"formats":["cbz","cbz"]}})"));
  assert(!manifestOk(R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":"cbz"})"));
  assert(!manifestOk(
      R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":{"formats":["cbz"],"name":"一二三四五六七八九十一二三四五六七八九十一二三四五"}})"));
  assert(manifestOk(
      R"({"id":"c","api":8,"permissions":["reader.engine"],"reader":{"formats":["cbz"],"name":"一二三四五六七八九十一二三四五六七八九十一二三四"}})"));
  std::puts("PASS manifest/rules");
}

// ---- reading engines ------------------------------------------------------------------------

void engineDispatch() {
  using namespace apps::engines;
  assert(formatOf("/Comics/One Piece.CBZ") == "cbz");
  assert(formatOf("/Books/a.b/c") == "");    // a dot in a folder name
  assert(formatOf("/Books/readme") == "");
  assert(formatOf("/Books/x.") == "");
  assert(!bookFileListed("Crash_Report_1.txt", UINT16_MAX));
  assert(!bookFileListed("poster.png", UINT16_MAX));
  assert(!bookFileListed(".bobo", UINT16_MAX));
  assert(formatLabel(formatOf("/Comics/Tale.CbR")) == "CBR");
  Choices c;
  assert(c.get("cbz").empty());
  assert(c.set("cbz", "comic.fast") && !c.set("cbz", "comic.fast"));
  assert(c.set("epub", "reader.x"));
  JsonDocument doc;
  c.toJson(doc);
  Choices back;
  assert(back.fromJson(doc) && back.get("cbz") == "comic.fast" && back.get("epub") == "reader.x");
  assert(back.forgetApp("comic.fast") && back.get("cbz").empty() && back.get("epub") == "reader.x");
  assert(back.set("epub", "") && back.entries().empty());
  JsonDocument bad = parse(R"({"v":1,"formats":{"exe":"x","cbz":""}})");
  assert(back.fromJson(bad) && back.entries().empty());

  // Selection and visibility use the same snapshot; a recent or one-time
  // choice wins only while that engine is usable and still handles the file.
  for (const std::string f : {"epub", "txt", "md", "cbz", "cbr", "zip", "pdf", "mobi", "azw3", "fb2"}) {
    const bool native = f == "epub" || f == "txt" || f == "md" || f == "cbz";
    const std::string name = "My.book." + formatLabel(f);
    const auto fallback = native ? Route::System : Route::Unavailable;
    assert(systemFormat(f) == native && engineOnly(f) == !native);
    std::vector<Candidate> cands{{"a", false, {f}, "First"}, {"b", true, {"other"}, "Second"}};
    assert(bookFileListed(name, usableFormats(cands)) == native);
    assert(formatsWithEngines(cands).empty());
    assert(pick(f, "a", "a", cands).route == fallback);
    cands[0].usable = true;
    assert(bookFileListed(name, usableFormats(cands)));
    assert(formatsWithEngines(cands) == std::vector<std::string>{f});
    const auto single = pick(f, "", "", cands);
    assert(native ? single.route == Route::System : single.route == Route::App && single.appId == "a");
    cands[1].formats = {f};
    assert(pick(f, "", "", cands).route == (native ? Route::System : Route::Choose));
    assert(pick(f, "gone", "gone", cands).route == (native ? Route::System : Route::Choose));
    assert(pick(f, "", "b", cands).appId == "b");
    assert(pick(f, "gone", "b", cands).appId == "b");
    assert(pick(f, "a", "b", cands).appId == "a");
    assert(pick(f, kSystem, "b", cands).route == (native ? Route::System : Route::App));
    cands[0].formats.clear();
    assert(pick(f, "a", "a", cands).route == (native ? Route::System : Route::App));
    cands.clear();
    assert(pick(f, "a", "a", cands).route == fallback);
    assert(!bookFileListed("My.book.exe", usableFormats(cands)));
  }
  assert(pick("exe", "a", "a", {{"a", true, {"exe"}, "First"}}).route == Route::Unavailable);
  std::puts("PASS engines/dispatch");
}

// ---- 最近阅读 ----------------------------------------------------------------------------------

std::vector<std::string> gone;
std::vector<std::string> installed;
bool fileMissing(const std::string& path) {
  for (const auto& g : gone)
    if (g == path) return true;
  return false;
}
bool appInstalled(const std::string& id) {
  for (const auto& i : installed)
    if (i == id) return true;
  return false;
}

void recentJson() {
  // A file written by firmware before API 8 reads unchanged, with the new fields empty.
  JsonDocument old = parse(
      R"({"books":[{"path":"/Books/a.epub","title":"A","author":"X","coverBmpPath":"/c.bmp"},{"path":"/B.txt","title":"B"}]})");
  std::vector<RecentBook> books;
  recentbooks::fromJson(old, books);
  assert(books.size() == 2 && books[0].title == "A" && books[0].app.empty() && books[0].ref.empty() &&
         books[0].progress == -1 && books[1].author.empty());
  // Written back: no API 8 keys for those, so older firmware reads the same file.
  JsonDocument out;
  recentbooks::toJson(books, out);
  std::string text;
  serializeJson(out, text);
  assert(text.find("\"app\"") == std::string::npos && text.find("\"ref\"") == std::string::npos &&
         text.find("progress") == std::string::npos);
  // API 8 fields round-trip.
  RecentBook e;
  e.title = "第 3 章";
  e.ref = "ch3:p12";
  e.progress = 37;
  recentbooks::putApp(books, "net.reader", "b42", e);
  out.clear();
  recentbooks::toJson(books, out);
  std::vector<RecentBook> back;
  recentbooks::fromJson(out, back);
  assert(back.size() == 3 && back[0].path == "app:net.reader/b42" && back[0].app == "net.reader" &&
         back[0].ref == "ch3:p12" && back[0].progress == 37 && recentbooks::appEntryKey(back[0]) == "b42");
  // An app entry without its app, and an out-of-range progress, are not trusted.
  JsonDocument odd = parse(R"({"books":[{"path":"app:x/1","title":"T"},{"path":"/a.cbz","app":"c","progress":250}]})");
  recentbooks::fromJson(odd, back);
  assert(back.size() == 1 && back[0].path == "/a.cbz" && back[0].progress == -1);
  // Malformed / missing books: empty.
  JsonDocument none = parse(R"({"x":1})");
  recentbooks::fromJson(none, back);
  assert(back.empty());
  std::puts("PASS recent/json");
}

void recentApps() {
  std::vector<RecentBook> books;
  for (int i = 0; i < 4; ++i) recentbooks::openedBySystem(books, "/b" + std::to_string(i) + ".epub", "B", "", "");
  // Per app at most 3 home entries: the 4th drops that app's oldest.
  for (int i = 1; i <= 4; ++i) {
    RecentBook e;
    e.title = "T" + std::to_string(i);
    recentbooks::putApp(books, "net.reader", "k" + std::to_string(i), e);
  }
  int mine = 0;
  for (const auto& b : books) mine += recentbooks::isAppEntry(b) && b.app == "net.reader";
  assert(mine == 3);
  for (const auto& b : books) assert(b.path != "app:net.reader/k1");
  assert(books[0].path == "app:net.reader/k4");
  // Putting an existing key moves it to the front and does not evict.
  RecentBook again;
  again.title = "T2 again";
  recentbooks::putApp(books, "net.reader", "k2", again);
  assert(books[0].path == "app:net.reader/k2" && books[0].title == "T2 again");
  mine = 0;
  for (const auto& b : books) mine += recentbooks::isAppEntry(b);
  assert(mine == 3);
  // Another app has its own 3.
  RecentBook other;
  other.title = "O";
  recentbooks::putApp(books, "other.app", "o1", other);
  assert(books[0].app == "other.app");
  // The total stays capped.
  for (int i = 0; i < 12; ++i) recentbooks::openedBySystem(books, "/more" + std::to_string(i) + ".txt", "M", "", "");
  assert(static_cast<int>(books.size()) == recentbooks::kMaxBooks);
  // remove / clear.
  books.clear();
  RecentBook x;
  x.title = "X";
  recentbooks::putApp(books, "a", "1", x);
  recentbooks::putApp(books, "a", "2", x);
  recentbooks::putApp(books, "b", "1", x);
  assert(recentbooks::removeApp(books, "a", "1") && !recentbooks::removeApp(books, "a", "1"));
  assert(recentbooks::clearApp(books, "a") && books.size() == 1 && books[0].app == "b");
  std::puts("PASS recent/apps");
}

void recentEngines() {
  std::vector<RecentBook> books;
  recentbooks::openedBySystem(books, "/c/one.cbz", "One", "", "");
  recentbooks::openedByEngine(books, "/c/one.cbz", "", "", "", "comic.fast");
  assert(books[0].app == "comic.fast" && books[0].title == "One");  // keeps the library's title
  assert(recentbooks::setEnginePosition(books, "/c/one.cbz", "comic.fast", "page=12", 40));
  assert(!recentbooks::setEnginePosition(books, "/c/one.cbz", "other.engine", "x", 1));  // not its entry
  assert(books[0].ref == "page=12" && books[0].progress == 40);
  // The same engine again keeps its ref; another engine starts afresh; the system clears it.
  recentbooks::openedByEngine(books, "/c/one.cbz", "", "", "", "comic.fast");
  assert(books[0].ref == "page=12");
  recentbooks::openedByEngine(books, "/c/one.cbz", "", "", "", "comic.slow");
  assert(books[0].app == "comic.slow" && books[0].ref.empty() && books[0].progress == -1);
  recentbooks::setEnginePosition(books, "/c/one.cbz", "comic.slow", std::string(300, 'r'), 7);
  assert(books[0].ref.size() == recentbooks::kMaxRefBytes);
  recentbooks::openedBySystem(books, "/c/one.cbz", "One", "", "");
  assert(books[0].app.empty() && books[0].ref.empty());
  // Uninstalling an engine: the books it opened stay, with the system.
  recentbooks::openedByEngine(books, "/c/two.cbz", "Two", "", "", "comic.fast");
  RecentBook h;
  h.title = "H";
  recentbooks::putApp(books, "comic.fast", "h", h);
  assert(recentbooks::forgetApp(books, "comic.fast"));
  for (const auto& b : books) assert(b.app != "comic.fast");
  assert(books.size() == 2);
  std::puts("PASS recent/engines");
}

void recentPrune() {
  std::vector<RecentBook> books;
  recentbooks::openedBySystem(books, "/keep.epub", "K", "", "");
  recentbooks::openedBySystem(books, "/gone.epub", "G", "", "");
  recentbooks::openedByEngine(books, "/engine-gone.cbz", "E", "", "", "comic.fast");
  RecentBook e;
  e.title = "App";
  recentbooks::putApp(books, "net.reader", "1", e);
  recentbooks::putApp(books, "removed.app", "1", e);
  gone = {"/gone.epub", "/engine-gone.cbz", "app:net.reader/1"};  // app paths are never files
  installed = {"net.reader", "comic.fast"};
  assert(recentbooks::prune(books, &fileMissing, &appInstalled));
  std::vector<std::string> paths;
  for (const auto& b : books) paths.push_back(b.path);
  // Installed app's entry stays (its path is no file); an uninstalled app's goes; files as before.
  assert(paths.size() == 2);
  assert(paths[0] == "app:net.reader/1" && paths[1] == "/keep.epub");
  assert(!recentbooks::prune(books, &fileMissing, &appInstalled));
  std::puts("PASS recent/prune");
}

// ---- keys -----------------------------------------------------------------------------------

using namespace bobo::svc;
constexpr ButtonMask U = mask(ButtonKey::Up), D = mask(ButtonKey::Down);

void frame(ButtonService& b, uint32_t t, ButtonMask down, ButtonMask consumed) {
  const auto f = b.sample(t, down, false);
  assert(f.consumed == consumed);
}
void click(ButtonService& b, uint32_t t, ButtonMask key, ButtonMask consumed) {
  frame(b, t, key, consumed);
  frame(b, t + 1, 0, consumed);
}

ButtonService metalio() {
  ButtonService b;  // samples Up/Down
  const GestureMask g[ButtonService::LendSlots] = {AllGestures, AllGestures, 0, 0, gestureBit(ButtonGesture::Short)};
  b.setLendable(U | D | mask(ButtonKey::Confirm), g);
  return b;
}

void lending() {
  ButtonService b = metalio();
  // The offer: Up/Down all gestures, Confirm short only (the AI key), nothing else.
  assert(b.lendable(U | D | mask(ButtonKey::Left) | mask(ButtonKey::Confirm), AllGestures) ==
         (U | D | mask(ButtonKey::Confirm)));
  assert(b.lendable(mask(ButtonKey::Confirm), gestureBit(ButtonGesture::Long)) == 0);  // capsule hold stays
  assert(b.lendableGestures(ButtonKey::Confirm) == gestureBit(ButtonGesture::Short));
  // Reserved roles are never lent, even with a malformed offer.
  ButtonService wild;
  const GestureMask all[ButtonService::LendSlots] = {7, 7, 7, 7, 7};
  wild.setLendable(0xffff, all);
  for (auto k : {ButtonKey::Back, ButtonKey::Home, ButtonKey::Ai, ButtonKey::Power, ButtonKey::Emergency, ButtonKey::Exit})
    assert(wild.lendable(mask(k), AllGestures) == 0 && wild.lendableGestures(k) == 0);
  // Only the granted App owner may claim.
  ButtonMask granted = 0;
  assert(b.claim(5, U, AllGestures, granted) == Result::Denied);
  assert(b.enter(ButtonScene::App, 5, false) == Result::Ok);
  assert(b.claim(5, U, AllGestures, granted) == Result::Denied);
  assert(b.enter(ButtonScene::App, 5, true) == Result::Ok);
  assert(b.claim(6, U, AllGestures, granted) == Result::Denied);
  assert(b.claim(5, 0xF000, AllGestures, granted) == Result::Invalid);
  assert(b.claim(5, U | mask(ButtonKey::Back) | mask(ButtonKey::Confirm), AllGestures, granted) == Result::Ok);
  assert(granted == (U | mask(ButtonKey::Confirm)));  // Back silently not lent
  assert(b.claimed(ButtonKey::Up) == AllGestures);
  assert(b.claimed(ButtonKey::Confirm) == gestureBit(ButtonGesture::Short));
  assert(b.claimed(ButtonKey::Down) == 0);
  std::puts("PASS keys/lending");
}

void appScene() {
  ButtonService b = metalio();
  // A background player owns the volume keys in the Player scene.
  assert(b.setMapping(ButtonScene::Player, ButtonKey::Up, ButtonGesture::Short, ButtonAction::VolumeUp) == Result::Ok);
  assert(b.setMapping(ButtonScene::Player, ButtonKey::Down, ButtonGesture::Short, ButtonAction::VolumeDown) == Result::Ok);
  // An app in front claims Up with short / long / double; Down stays the player's (fallback).
  assert(b.enter(ButtonScene::App, 9, true, ButtonScene::Player) == Result::Ok);
  ButtonMask granted = 0;
  assert(b.claim(9, U, AllGestures, granted) == Result::Ok && granted == U);
  ButtonEvent e{};
  click(b, 100, U, U);
  frame(b, 460, 0, 0);  // double window over: short
  assert(b.takeApp(9, e) == Result::Ok && e.source == ButtonKey::Up && e.gesture == ButtonGesture::Short);
  assert(b.takeSystem(e) == Result::NotFound);
  click(b, 1000, U, U);
  click(b, 1100, U, U);
  assert(b.takeApp(9, e) == Result::Ok && e.gesture == ButtonGesture::Double);
  frame(b, 2000, U, U);
  frame(b, 2600, U, U);
  assert(b.takeApp(9, e) == Result::Ok && e.gesture == ButtonGesture::Long);
  frame(b, 2601, 0, U);
  click(b, 3000, D, D);
  assert(b.takeSystem(e) == Result::Ok && e.action == ButtonAction::VolumeDown);  // unclaimed: volume as before
  assert(b.takeApp(9, e) == Result::NotFound);
  // Covered (another scene): the claim expires and Up is the player's again.
  assert(b.enter(ButtonScene::Player) == Result::Ok);
  assert(b.claimed(ButtonKey::Up) == 0);
  click(b, 4000, U, U);
  assert(b.takeSystem(e) == Result::Ok && e.action == ButtonAction::VolumeUp);
  assert(b.takeApp(9, e) == Result::Denied);
  // Back in front: the host claims again. A claim change of a held key is Busy.
  assert(b.enter(ButtonScene::App, 9, true, ButtonScene::Shell) == Result::Ok);
  frame(b, 5000, U, 0);  // held before the claim: not this app's press
  assert(b.claim(9, U, gestureBit(ButtonGesture::Short), granted) == Result::Busy);
  frame(b, 5001, 0, 0);
  assert(b.claim(9, U, gestureBit(ButtonGesture::Short), granted) == Result::Ok);
  click(b, 5100, U, U);
  assert(b.takeApp(9, e) == Result::Ok && e.gesture == ButtonGesture::Short);  // no double wait
  // Giving everything back.
  assert(b.claim(9, 0, 0, granted) == Result::Ok && granted == 0);
  click(b, 6000, U, 0);
  assert(b.takeApp(9, e) == Result::NotFound);
  std::puts("PASS keys/app-scene");
}

void tracker() {
  KeyGestureTracker t;
  ButtonGesture out[2];
  const GestureMask all = AllGestures, shortOnly = gestureBit(ButtonGesture::Short);
  // Short only: on release at once.
  assert(t.step(0, true, false, true, shortOnly, out) == 0);
  assert(t.step(80, false, true, false, shortOnly, out) == 1 && out[0] == ButtonGesture::Short);
  // An injected tap (press and release in one pass, the AI key's Confirm).
  assert(t.step(200, true, true, false, shortOnly, out) == 1 && out[0] == ButtonGesture::Short);
  // A hold without Long claimed: nothing.
  t.step(1000, true, false, true, shortOnly, out);
  assert(t.step(1600, false, false, true, shortOnly, out) == 0);
  assert(t.step(1700, false, true, false, shortOnly, out) == 0);
  // All gestures: double, long, and a short after the double window.
  t.reset();
  t.step(3000, true, false, true, all, out);
  assert(t.step(3050, false, true, false, all, out) == 0);  // waiting for a second press
  t.step(3200, true, false, true, all, out);
  assert(t.step(3250, false, true, false, all, out) == 1 && out[0] == ButtonGesture::Double);
  t.step(4000, true, false, true, all, out);
  assert(t.step(4600, false, false, true, all, out) == 1 && out[0] == ButtonGesture::Long);
  assert(t.step(4700, false, true, false, all, out) == 0);
  t.step(5000, true, true, false, all, out);
  assert(t.step(5400, false, false, false, all, out) == 1 && out[0] == ButtonGesture::Short);
  std::puts("PASS keys/tracker");
}

}  // namespace

int main(int argc, char** argv) {
  const std::string which = argc > 1 ? argv[1] : "all";
  const struct {
    const char* name;
    void (*run)();
  } cases[] = {{"names", permissionNames}, {"store", offTable},       {"manifest", manifestRules},
               {"engines", engineDispatch}, {"recent-json", recentJson}, {"recent-apps", recentApps},
               {"recent-engines", recentEngines}, {"recent-prune", recentPrune}, {"lending", lending},
               {"app-scene", appScene},    {"tracker", tracker}};
  int ran = 0;
  for (const auto& c : cases) {
    if (which != "all" && which != c.name) continue;
    c.run();
    ++ran;
  }
  if (!ran) {
    std::fprintf(stderr, "unknown case %s\n", which.c_str());
    return 2;
  }
  return 0;
}
