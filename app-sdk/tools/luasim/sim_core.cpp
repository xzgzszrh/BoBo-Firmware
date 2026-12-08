// See sim_core.h.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

// Peak timers / regions come from the session's internal state (test tool only; no runtime change).
#define private public
#include <BoboLua.h>
#undef private
#include "LuaInternal.h"

#include <FreeInkUICore.h>

#include "SimRenderer.h"
#include "apps/lua/LightAppGestures.h"
#include "apps/lua/LuaGfxCanvas.h"
#include "png1.h"
#include "sim_canvas.h"
#include "sim_core.h"

namespace {
std::string g_traceback;  // set by luasim_traceback while a callback fails (one thread)
}

// sim_vm_hooks.h routes LuaVm.cpp's luaL_traceback call here.
extern "C" void luasim_traceback(lua_State* L, lua_State* L1, const char* msg, const int level) {
  luaL_traceback(L, L1, msg, level);
  const char* t = lua_tostring(L, -1);
  g_traceback = t ? t : "";
}

namespace luasim {

std::string jsonString(const std::string& s) {
  std::string o = "\"";
  for (const unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          o += buf;
        } else {
          o += static_cast<char>(c);
        }
    }
  }
  return o + "\"";
}

namespace {

std::string jsonList(const std::vector<std::string>& items, const bool quote) {
  std::string o = "[";
  for (size_t i = 0; i < items.size(); ++i) o += (i ? "," : "") + (quote ? jsonString(items[i]) : items[i]);
  return o + "]";
}

const char* kindName(const bobolua::Vm::ErrorKind k) {
  using K = bobolua::Vm::ErrorKind;
  switch (k) {
    case K::Source: return "source";
    case K::Load: return "load";
    case K::Runtime: return "runtime";
    case K::Budget: return "budget";
    case K::Memory: return "memory";
    default: return "none";
  }
}

bool keyOf(const std::string& s, bobolua::Key& k) {
  if (s != "up" && s != "down" && s != "confirm") return false;
  for (int i = 0; i < static_cast<int>(bobolua::Key::Count); ++i)
    if (s == bobolua::keyName(static_cast<bobolua::Key>(i))) {
      k = static_cast<bobolua::Key>(i);
      return true;
    }
  return false;
}

// The canvas as the board's firmware builds it: the S3 build here, the 4.7" build (its own icon set) from
// canvas_plus.cpp. Only up / down reach light apps on every board (LuaAppActivity).
std::unique_ptr<bobolua::Canvas> makeCanvas(const SimBoard& b, GfxRenderer& renderer) {
  const uint32_t keys = (1u << static_cast<int>(bobolua::Key::Up)) | (1u << static_cast<int>(bobolua::Key::Down));
  if (b.largeDigits) return makePlusCanvas(renderer, b.statusBar, b.scalePercent, keys);
  apps::lua::LuaGfxCanvas::Config cfg;
  cfg.statusBarHeight = b.statusBar;
  cfg.touch = true;
  cfg.keyMask = keys;
  cfg.scalePercent = b.scalePercent;
  return std::make_unique<apps::lua::LuaGfxCanvas>(renderer, cfg);
}

constexpr size_t kMaxStepLogs = 200;
constexpr size_t kMaxLayoutNotes = 60;
constexpr int64_t kBootUtc = 1795262400;  // 2026-11-21 08:00 UTC

}  // namespace

class SimSystem final : public bobolua::System {
 public:
  explicit SimSystem(Session::Impl& s) : s_(s) {}
  void* heapRealloc(void* ptr, size_t bytes) override { return std::realloc(ptr, bytes); }
  void heapFree(void* ptr) override { std::free(ptr); }
  void commit(const bobolua::Rect* rects, int count, bobolua::Refresh mode) override;
  void requestFullRefresh() override;
  uint32_t monotonicMs() override;
  bool utcSeconds(int64_t& out) override;
  int32_t tzOffsetSeconds() override { return 8 * 3600; }
  uint64_t entropy64() override;
  const char* locale() override;
  void log(const char* line) override;
  FileResult readFile(const char* name, char* buf, size_t cap, size_t& len) override;
  bool writeFile(const char* name, const char* data, size_t len) override;
  void requestExit() override {}
  bool exitRequested() override { return false; }
  bool available(const char* service) override {
    return !std::strcmp(service, "haptic") || !std::strcmp(service, "input.text");
  }
  int textInput(const char* title, const char* initial, int maxBytes) override;
  int haptic(int ms) override;
#ifdef LS_API8
  uint32_t buttonsAvailable() override;
  uint32_t buttonsGestures(uint32_t key) override;
  int buttonsClaim(uint32_t keys, uint32_t gestures, uint32_t& granted) override;
  uint32_t claimed = 0, gestures = 0;
#endif

 private:
  Session::Impl& s_;
};

struct Session::Impl {
  Impl(const SimBoard& b, const uint8_t* ttf, const size_t n, const SessionOptions& o)
      : board(b), opt(o), panel(b, ttf, n, o.systemFont, o.systemFontBytes), sys(*this), canvas(makeCanvas(b, panel.renderer)), vm(sys, *canvas),
        rng(o.seed) {
    shownFb = panel.fb;
  }

  const SimBoard& board;
  SessionOptions opt;
  SimPanel panel;
  SimSystem sys;
  std::unique_ptr<bobolua::Canvas> canvas;
  bobolua::Vm vm;
  uint64_t rng;

  bobolua::Manifest manifest;
  std::string source;
  std::map<std::string, std::string> files;

  std::vector<uint8_t> shownFb, shownBits;
  uint32_t serial = 0, bitsSerial = 0xFFFFFFFFu;
  uint32_t clockMs = 1000;
  bool fullRequested = false;
  bool covered = false;
  bool keyboardOpen = false;

  // Current step.
  std::vector<std::string> commits, commitText, logs, notes;
  std::string error = "null", errorText, shot, human;
  bool reported = false;

  // Totals.
  int steps = 0, commitCount = 0, halfCount = 0, timersPeak = 0, regionsPeak = 0;
  uint32_t maxInstructions = 0, heapPeak = 0, heapLimit = 0, callbacksDone = 0, callbacksLive = 0;
  bool everExited = false;
  std::vector<std::string> errors, scriptErrors;
  std::vector<std::string> fit, off, overlap;
  std::set<std::string> layoutSeen;

  void beginStep() {
    commits.clear();
    commitText.clear();
    logs.clear();
    notes.clear();
    error = "null";
    errorText.clear();
    shot.clear();
    g_traceback.clear();
  }

  void layoutNote(const std::string& line) {
    // kit.lua: "FIT <text>" (text wider than its box), "OFF <id>" (outside the screen), "OVERLAP a / b".
    const char* kinds[3] = {"FIT ", "OFF ", "OVERLAP "};
    std::vector<std::string>* lists[3] = {&fit, &off, &overlap};
    for (int k = 0; k < 3; ++k) {
      if (line.rfind(kinds[k], 0) != 0) continue;
      const std::string what = line.substr(std::strlen(kinds[k]));
      if (lists[k]->size() < kMaxLayoutNotes && layoutSeen.insert(kinds[k] + what).second) lists[k]->push_back(what);
    }
  }

  void sample() {
    const bobolua::Stats st = vm.stats();
    maxInstructions = std::max(maxInstructions, st.maxInstructions);
    heapPeak = std::max(heapPeak, static_cast<uint32_t>(st.heapPeak));
    if (st.heapLimit) heapLimit = static_cast<uint32_t>(st.heapLimit);
    callbacksLive = st.callbacks;
    if (vm.impl_) {
      int timers = 0;
      for (const auto& t : vm.impl_->timers) timers += t.active ? 1 : 0;
      timersPeak = std::max(timersPeak, timers);
      regionsPeak = std::max(regionsPeak, vm.impl_->regionCount);
    }
  }

  void report() {
    sample();
    if (vm.running() || reported) return;
    reported = true;
    callbacksDone += callbacksLive;
    callbacksLive = 0;
    if (vm.exited()) {
      everExited = true;
      notes.push_back("app exited");
    } else if (vm.errorKind() != bobolua::Vm::ErrorKind::None) {
      std::string tb = g_traceback;
      error = std::string("{\"kind\":") + jsonString(kindName(vm.errorKind())) + ",\"message\":" + jsonString(vm.error()) +
              ",\"traceback\":" + (tb.empty() ? std::string("null") : jsonString(tb)) + "}";
      errors.push_back(error);
      errorText = std::string("ERROR (") + kindName(vm.errorKind()) + "): " + vm.error();
    }
  }

  void drainDue() {
    for (int i = 0; i < 10000 && vm.running() && vm.nextTimerMs() == 0; ++i) vm.runTimers();
    report();
  }

  void dispatch(const bobolua::Event& e) {
    if (!vm.running()) {
      notes.push_back("app not running: input ignored");
      return;
    }
    vm.dispatch(e);
    report();
    drainDue();
  }

  void startApp() {
    covered = false;
#ifdef LS_API8
    sys.claimed = sys.gestures = 0;
#endif
    reported = false;
    vm.start(manifest, source.data(), source.size());
    report();
    drainDue();
  }

  void stopApp() {
    if (!vm.running()) return;
    sample();
    vm.stop();
    callbacksDone += callbacksLive;
    callbacksLive = 0;
    reported = true;
  }

  std::string stepJson(const std::string& cmd) {
    sample();
    std::string o = "{\"i\":" + std::to_string(steps) + ",\"cmd\":" + jsonString(cmd);
    o += std::string(",\"running\":") + (vm.running() ? "true" : "false");
    o += std::string(",\"exited\":") + (vm.exited() ? "true" : "false");
    o += std::string(",\"changed\":") + (commits.empty() ? "false" : "true");
    o += ",\"commits\":" + jsonList(commits, false);
    o += ",\"logs\":" + jsonList(logs, true);
    o += ",\"notes\":" + jsonList(notes, true);
    o += ",\"instr\":" + std::to_string(vm.stats().lastInstructions);
    o += ",\"error\":" + error;
    o += ",\"shot\":" + (shot.empty() ? std::string("null") : jsonString(shot));
    o += "}";
    human = "> " + cmd + "\n";
    for (const auto& l : logs) human += "  log: " + l + "\n";
    for (const auto& c : commitText) human += "  " + c + "\n";
    for (const auto& n : notes) human += "  " + n + "\n";
    if (!errorText.empty()) human += "  " + errorText + "\n";
    ++steps;
    return o;
  }
};

void SimSystem::commit(const bobolua::Rect* rects, const int count, const bobolua::Refresh mode) {
  const bool half = mode == bobolua::Refresh::Half || s_.fullRequested;
  s_.fullRequested = false;
  ++s_.commitCount;
  if (half) ++s_.halfCount;
  ++s_.serial;
  s_.shownFb = s_.panel.fb;
  std::string o = std::string("{\"mode\":\"") + (half ? "half" : "fast") + "\",\"rects\":[";
  std::string t = std::string("commit ") + (half ? "half" : "fast");
  for (int i = 0; i < count; ++i) {
    const auto& r = rects[i];
    o += (i ? "," : "") + std::string("[") + std::to_string(r.x) + "," + std::to_string(r.y) + "," +
         std::to_string(r.w) + "," + std::to_string(r.h) + "]";
    t += " [" + std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.w) + "x" + std::to_string(r.h) + "]";
  }
  s_.commits.push_back(o + "]}");
  s_.commitText.push_back(t);
}
void SimSystem::requestFullRefresh() { s_.fullRequested = true; }
uint32_t SimSystem::monotonicMs() { return s_.clockMs; }
bool SimSystem::utcSeconds(int64_t& out) {
  out = kBootUtc + s_.clockMs / 1000;
  return true;
}
uint64_t SimSystem::entropy64() {
  s_.rng = s_.rng * 6364136223846793005ULL + 1442695040888963407ULL;
  return s_.rng ^ (s_.rng >> 29);
}
const char* SimSystem::locale() { return s_.opt.locale.c_str(); }
void SimSystem::log(const char* line) {
  std::string l = line ? line : "";
  const std::string prefix = s_.manifest.id + ": ";
  if (l.rfind(prefix, 0) == 0) s_.layoutNote(l.substr(prefix.size()));
  if (s_.logs.size() < kMaxStepLogs) s_.logs.push_back(l);
}
bobolua::System::FileResult SimSystem::readFile(const char* name, char* buf, const size_t cap, size_t& len) {
  const auto it = s_.files.find(name);
  if (it == s_.files.end()) return FileResult::Missing;
  if (it->second.size() > cap) return FileResult::Error;
  std::memcpy(buf, it->second.data(), it->second.size());
  len = it->second.size();
  return FileResult::Ok;
}
bool SimSystem::writeFile(const char* name, const char* data, const size_t len) {
  s_.files[name] = std::string(data, len);
  return true;
}
#ifdef LS_API8
// Two Metalio profiles with a documented short confirm. sf57 is a layout profile from a
// separate firmware tree, not evidence its VM supports API 8 or has a borrowable confirm.
uint32_t SimSystem::buttonsAvailable() {
  return !std::strcmp(s_.board.name, "sf57") ? 0 : bobolua::kClaimUp | bobolua::kClaimDown | bobolua::kClaimConfirm;
}
uint32_t SimSystem::buttonsGestures(uint32_t key) {
  if (!(buttonsAvailable() & key)) return 0;
  return key == bobolua::kClaimConfirm ? 1 : 7;
}
int SimSystem::buttonsClaim(uint32_t keys, uint32_t requested, uint32_t& granted) {
  claimed = granted = 0;
  gestures = requested;
  if (!(s_.manifest.permissions & bobolua::kPermButtons)) return bobolua::kDenied;
  for (auto key : {bobolua::kClaimUp, bobolua::kClaimDown, bobolua::kClaimConfirm}) {
    if ((keys & key) && (requested & buttonsGestures(key))) granted |= key;
  }
  claimed = granted;
  return bobolua::kOk;
}
#endif

int SimSystem::textInput(const char* title, const char* initial, const int maxBytes) {
  if (s_.keyboardOpen) return bobolua::kBusy;
  s_.keyboardOpen = true;
  s_.notes.push_back(std::string("keyboard: \"") + title + "\" initial \"" + initial + "\" max " + std::to_string(maxBytes));
  return bobolua::kOk;
}
int SimSystem::haptic(const int ms) {
  s_.notes.push_back("haptic " + std::to_string(ms) + " ms");
  return bobolua::kOk;
}

Session::Session(const SimBoard& board, const uint8_t* ttf, const size_t ttfBytes, const SessionOptions& options)
    : impl_(std::make_unique<Impl>(board, ttf, ttfBytes, options)) {}
Session::~Session() {
  if (impl_) impl_->stopApp();
}
bool Session::ok() const { return impl_->panel.ok(); }
const SimBoard& Session::board() const { return impl_->board; }
int Session::width() const { return impl_->panel.width(); }
int Session::height() const { return impl_->panel.height(); }

void Session::setApp(const std::string& id, const std::vector<std::string>& permissions, const std::string& source, int api) {
#ifdef LS_API8
  // Set the manifest version when the VM supports version-specific key discovery.
  auto setApi = [api]<typename T>(T& m) { if constexpr (requires { m.api; }) m.api = api; };
  setApi(impl_->manifest);
#endif
  impl_->manifest.id = id;
  impl_->manifest.permissions = 0;
  for (const auto& p : permissions) impl_->manifest.permissions |= bobolua::permissionBit(p.c_str());
  impl_->source = source;
}

std::string Session::start() {
  Impl& s = *impl_;
  s.beginStep();
  s.stopApp();
  s.startApp();
  return s.stepJson("start");
}

std::string Session::stop() {
  Impl& s = *impl_;
  s.beginStep();
  s.stopApp();
  return s.stepJson("stop");
}

std::string Session::command(const std::string& raw) {
  Impl& s = *impl_;
  std::string line = raw;
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
  size_t lead = 0;
  while (lead < line.size() && line[lead] == ' ') ++lead;
  line.erase(0, lead);
  if (line.empty() || line[0] == '#') return "";
  if (line == "start") return start();
  if (line == "stop") return stop();
  s.beginStep();
  std::stringstream ss(line);
  std::string cmd;
  ss >> cmd;
  bobolua::Event e;
  bool send = true;
  const auto bad = [&](const std::string& why) {
    s.notes.push_back(why);
    s.scriptErrors.push_back(jsonString(line + ": " + why));
    send = false;
  };
  const int W = s.panel.width(), H = s.panel.height();
  // A swipe from (x, y) by (dx, dy) screens: the system's Back zone takes it (LuaAppActivity::backEdgeFraction).
  const auto swipe = [&](const int x, const int y, const int x2, const int y2) {
    e.type = bobolua::Event::Type::Swipe;
    e.x = x, e.y = y;
    const int ddx = x2 - x, ddy = y2 - y;
    if (std::abs(ddx) >= std::abs(ddy)) e.dx = ddx < 0 ? -1 : 1, e.dy = 0;
    else e.dx = 0, e.dy = ddy < 0 ? -1 : 1;
    if (freeink::ui::edgeSwipe(freeink::ui::ScreenEdge::Left, x, y, x2, y2, W, H, lightapp::kBackEdgeFrac)) {
      s.notes.push_back("system back (right swipe from the leftmost " + std::to_string(static_cast<int>(W * lightapp::kBackEdgeFrac)) +
                        " px): the app stops");
      send = false;
      s.stopApp();
    }
  };
  if (cmd == "key") {
    std::string k, l, extra;
    ss >> k >> l;
    e.type = bobolua::Event::Type::Key;
    if (!keyOf(k, e.key)) bad("key must be up, down or confirm");
    else if ((l != "" && l != "short" && l != "long" && l != "double") || (ss >> extra)) bad("bad key gesture");
    else if (s.covered) send = false;  // the system owns input while the app is covered
    else {
      e.longPress = l == "long";
#ifdef LS_API8
      const auto bit = bobolua::claimKeyBit(k.c_str());
      const uint8_t gesture = l == "double" ? 4 : e.longPress ? 2 : 1;
      if (s.sys.claimed & bit) {
        if (s.sys.gestures & s.sys.buttonsGestures(bit) & gesture) {
          e.claimedKey = bit;
          e.gesture = gesture;
        } else {
          send = false;  // a claimed key does not also emit legacy events
          s.notes.push_back("gesture not lent: no app event");
        }
      } else
#endif
      if (k == "confirm" || l == "double") {
        send = false;
        s.notes.push_back("key not lent: no app event");
      }
    }
  } else if (cmd == "tap" || cmd == "long_tap") {
    e.type = cmd == "tap" ? bobolua::Event::Type::Tap : bobolua::Event::Type::LongTap;
    if (!(ss >> e.x >> e.y)) bad("tap needs X Y");
  } else if (cmd == "tap_id" || cmd == "long_tap_id") {
    std::string id;
    int index = -1;
    ss >> id >> index;
    bobolua::Rect r;
    if (!s.vm.findRegion(id.c_str(), index, r)) {
      bad("no region " + id + (index >= 0 ? " " + std::to_string(index) : ""));
    } else {
      e.type = cmd == "tap_id" ? bobolua::Event::Type::Tap : bobolua::Event::Type::LongTap;
      e.x = r.x + r.w / 2;
      e.y = r.y + r.h / 2;
      s.notes.push_back("tap " + std::to_string(e.x) + " " + std::to_string(e.y));
    }
  } else if (cmd == "swipe") {
    std::string d;
    int x = 0, y = 0;
    ss >> d;
    if (!(ss >> x >> y)) x = W / 2, y = H / 2;
    const int dx = d == "left" ? -1 : d == "right" ? 1 : 0, dy = d == "up" ? -1 : d == "down" ? 1 : 0;
    if (!dx && !dy) bad("swipe left|right|up|down");
    else swipe(x, y, x + dx * W / 3, y + dy * H / 3);
  } else if (cmd == "drag") {
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    if (!(ss >> x1 >> y1 >> x2 >> y2)) bad("drag needs X1 Y1 X2 Y2");
    else swipe(x1, y1, x2, y2);
  } else if (cmd == "wait") {
    long ms = 0;
    ss >> ms;
    send = false;
    if (ms < 0 || ms > 7L * 86400000L) {
      bad("wait 0..604800000 ms");
    } else {
      while (ms > 0 && s.vm.running()) {
        const int32_t next = s.vm.nextTimerMs();
        if (next < 0 || next > ms) {
          s.clockMs += static_cast<uint32_t>(ms);
          ms = 0;
          break;
        }
        s.clockMs += static_cast<uint32_t>(next);
        ms -= next;
        s.vm.runTimers();
        s.report();
      }
      if (ms > 0) s.clockMs += static_cast<uint32_t>(ms);
      s.drainDue();
    }
  } else if (cmd == "cover") {
    s.covered = true;
    e.type = bobolua::Event::Type::Suspend;
  } else if (cmd == "uncover") {
    s.covered = false;
    if (s.vm.running()) {
      s.vm.dispatch(bobolua::Event{bobolua::Event::Type::Resume});
      s.report();
    }
    e.type = bobolua::Event::Type::Redraw;
  } else if (cmd == "restart") {
    send = false;
    s.stopApp();
    s.startApp();
  } else if (cmd == "text" || cmd == "text_cancel") {
    std::string value;
    std::getline(ss, value);
    if (!value.empty() && value[0] == ' ') value.erase(0, 1);
    if (!s.keyboardOpen) {
      bad("no keyboard open");
    } else {
      s.keyboardOpen = false;
      static std::string held;  // valid during dispatch
      held = value;
      e.type = bobolua::Event::Type::Text;
      e.value = cmd == "text" ? 1 : 0;
      e.text = held.c_str();
    }
  } else if (cmd == "put") {
    std::string name, rest;
    ss >> name;
    std::getline(ss, rest);
    if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
    s.files[name] = rest;
    send = false;
  } else if (cmd == "shot") {
    ss >> s.shot;
    if (s.shot.empty()) s.shot = "shot" + std::to_string(s.steps);
    send = false;
  } else {
    bad("unknown command");
  }
  if (send) s.dispatch(e);
  return s.stepJson(line);
}

std::string Session::summary() const {
  Impl& s = *impl_;
  s.sample();
  std::string o = "{\"board\":" + jsonString(s.board.name) + ",\"w\":" + std::to_string(s.panel.width()) +
                  ",\"h\":" + std::to_string(s.panel.height());
  o += ",\"ok\":" + std::string(s.errors.empty() && s.scriptErrors.empty() ? "true" : "false");
  o += std::string(",\"systemFont\":") + (s.panel.systemFont() ? "true" : "false");
  o += ",\"steps\":" + std::to_string(s.steps);
  o += ",\"commits\":" + std::to_string(s.commitCount) + ",\"half\":" + std::to_string(s.halfCount);
  o += std::string(",\"running\":") + (s.vm.running() ? "true" : "false");
  o += std::string(",\"exited\":") + (s.everExited ? "true" : "false");
  o += ",\"errors\":" + jsonList(s.errors, false);
  o += ",\"scriptErrors\":" + jsonList(s.scriptErrors, false);
  o += ",\"stats\":{\"callbacks\":" + std::to_string(s.callbacksDone + s.callbacksLive) +
       ",\"maxInstructions\":" + std::to_string(s.maxInstructions) + ",\"instructionLimit\":5000000" +
       ",\"heapPeak\":" + std::to_string(s.heapPeak) + ",\"heapLimit\":" + std::to_string(s.heapLimit ? s.heapLimit : 1048576) +
       ",\"sourceBytes\":" + std::to_string(s.source.size()) + "}";
  o += ",\"peaks\":{\"timers\":" + std::to_string(s.timersPeak) + ",\"timerLimit\":" + std::to_string(bobolua::kMaxTimers) +
       ",\"regions\":" + std::to_string(s.regionsPeak) + ",\"regionLimit\":" + std::to_string(bobolua::kMaxRegions) + "}";
  o += ",\"layout\":{\"fit\":" + jsonList(s.fit, true) + ",\"off\":" + jsonList(s.off, true) +
       ",\"overlap\":" + jsonList(s.overlap, true) + "}";
  return o + "}";
}

const std::vector<uint8_t>& Session::shown() {
  Impl& s = *impl_;
  if (s.bitsSerial != s.serial) {
    s.panel.portraitBits(s.shownFb, s.shownBits);
    s.bitsSerial = s.serial;
  }
  return s.shownBits;
}

uint32_t Session::frameSerial() const { return impl_->serial; }
const std::string& Session::lastText() const { return impl_->human; }

std::vector<uint8_t> Session::png() {
  const auto& bits = shown();
  return encodePng1(bits.data(), width(), height());
}

std::map<std::string, std::string>& Session::files() { return impl_->files; }

}  // namespace luasim
