#pragma once
// One simulated light-app session: the firmware's Lua runtime (lib/BoboLua), its canvas
// (src/apps/lua/LuaGfxCanvas) on the production renderer (SimRenderer.h) for one board, driven
// one script line at a time (app-sdk/ai/SCRIPT.md). Shared by the native CLI (sim_main.cpp) and
// the WebAssembly module (sim_wasm.cpp): the same inputs give the same frames and the same JSON.
//
// Every step returns a JSON object:
//   {"i":3,"cmd":"tap 100 200","running":true,"exited":false,"changed":true,
//    "commits":[{"mode":"fast","rects":[[x,y,w,h],...]}],"logs":["..."],"notes":["system back ..."],
//    "instr":1234,"error":null|{"kind":"runtime","message":"main.lua:12: ...","traceback":"..."},
//    "shot":"name"|null}
// summary() returns the session totals (stats, peaks, layout warnings, errors).
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct SimBoard;

namespace luasim {

struct SessionOptions {
  std::string locale = "zh_CN";
  uint64_t seed = 0x5EED2026ULL;
  // The SD-card system font (BoBoSerifSC-Regular.ttf), chained behind the UI faces as on every shipped device.
  // nullptr simulates a board without it (debugging only). Owned by the caller; must outlive the session.
  const uint8_t* systemFont = nullptr;
  size_t systemFontBytes = 0;
};

class Session {
 public:
  // ttf (the embedded base font) stays owned by the caller and must outlive the session.
  Session(const SimBoard& board, const uint8_t* ttf, size_t ttfBytes, const SessionOptions& options = {});
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  bool ok() const;  // false when the font did not load
  const SimBoard& board() const;
  int width() const;
  int height() const;

  // The app: store id, app.json permission names, main.lua text. Takes effect at the next start.
  void setApp(const std::string& id, const std::vector<std::string>& permissions, const std::string& source, int api);
  // Starts the app (stops a running one first). JSON step.
  std::string start();
  // One script line. JSON step; "" for blank and comment lines.
  std::string command(const std::string& line);
  // Stops the app (stop() callback). JSON step.
  std::string stop();
  // Totals so far (JSON).
  std::string summary() const;

  // What the panel shows (the state at the last commit): portrait rows, MSB first, bit 1 = ink.
  const std::vector<uint8_t>& shown();
  uint32_t frameSerial() const;  // +1 on every commit
  const std::string& lastText() const;  // the last step as log lines ("> cmd", "  commit ...", "  log: ...")
  std::vector<uint8_t> png();    // 1-bit PNG of shown()
  // The app's private data folder (kv.txt): kept across restarts of this session.
  std::map<std::string, std::string>& files();

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

// JSON string literal for s (with quotes).
std::string jsonString(const std::string& s);

}  // namespace luasim
