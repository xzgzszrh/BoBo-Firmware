// luasim native CLI (local development and CI; the cloud and the browser use the WebAssembly build of the
// same sim_core). Usually started by luasim.py, which reads app.json.
//
//   luasim --board s3|plus|sf57 --app DIR --id ID [--perm a,b] --script FILE --out DIR --font TTF
//          [--system-font TTF] [--locale zh_CN] [--seed N] [--steps none|changed|all] [--data DIR]
//
// --font: the embedded base font (assets/fonts/BoBoSerifSC-Base.ttf). --system-font: the SD-card system font
// (BoBoSerifSC-Regular.ttf, on every shipped device), chained behind it; omitted = a board without it (debugging).
//
// Writes OUT/<shot>.png for every `shot NAME`, OUT/steps/NNN.png per step (--steps), OUT/result.json
// ({"summary": ..., "steps": [...]}, see sim_core.h) and prints the step log. --data: the app's data folder
// is read from and written back to DIR (kv.txt). Exit 1 when the app failed or the script was wrong.
#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "SimRenderer.h"
#include "check_core.h"
#include "sim_core.h"
#include <BoboLua.h>

namespace {

bool readAll(const std::string& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

bool writeAll(const std::string& path, const void* data, const size_t n) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const bool ok = std::fwrite(data, 1, n, f) == n;
  std::fclose(f);
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  // luasim check MAIN.lua [APP.json] [lua-api.json]: the static check report (JSON) on stdout.
  if (argc >= 3 && std::string(argv[1]) == "check") {
    std::string src, man = "{}", api;
    if (!readAll(argv[2], src)) {
      std::fprintf(stderr, "cannot read %s\n", argv[2]);
      return 2;
    }
    if (argc >= 4) readAll(argv[3], man);
    if (argc >= 5) readAll(argv[4], api);
    const std::string report = luasim::checkSource(src, man, api);
    std::printf("%s\n", report.c_str());
    return report.find("\"ok\":true") != std::string::npos ? 0 : 1;
  }
  std::string board = "s3", app, id = "app", perms, script, out = ".", font, systemFont, locale = "zh_CN",
              steps = "none", data;
  int api = 7;
  uint64_t seed = 0x5EED2026ULL;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--board") board = v;
    else if (k == "--app") app = v;
    else if (k == "--api") api = std::atoi(v.c_str());
    else if (k == "--id") id = v;
    else if (k == "--perm") perms = v;
    else if (k == "--script") script = v;
    else if (k == "--out") out = v;
    else if (k == "--font") font = v;
    else if (k == "--system-font") systemFont = v == "none" ? "" : v;
    else if (k == "--locale") locale = v;
    else if (k == "--seed") seed = std::strtoull(v.c_str(), nullptr, 0);
    else if (k == "--steps") steps = v;
    else if (k == "--data") data = v;
  }
  const SimBoard* b = simBoard(board.c_str());
  std::string source, lines, ttf, systemTtf;
  if (!b) {
    std::fprintf(stderr, "unknown board %s (s3, plus, sf57)\n", board.c_str());
    return 2;
  }
  if (!readAll(app + "/main.lua", source) || !readAll(script, lines) || !readAll(font, ttf)) {
    std::fprintf(stderr, "cannot read %s/main.lua, the script or the font\n", app.c_str());
    return 2;
  }
  if (!systemFont.empty() && !readAll(systemFont, systemTtf)) {
    std::fprintf(stderr, "cannot read the system font %s\n", systemFont.c_str());
    return 2;
  }
  std::vector<std::string> permissions;
  {
    std::stringstream ss(perms);
    std::string p;
    while (std::getline(ss, p, ',')) if (!p.empty()) permissions.push_back(p);
  }
  luasim::SessionOptions opt;
  opt.locale = locale;
  opt.seed = seed;
  if (!systemTtf.empty()) {
    opt.systemFont = reinterpret_cast<const uint8_t*>(systemTtf.data());
    opt.systemFontBytes = systemTtf.size();
  }
  luasim::Session sim(*b, reinterpret_cast<const uint8_t*>(ttf.data()), ttf.size(), opt);
  if (!sim.ok()) {
    std::fprintf(stderr, "the system font did not load\n");
    return 2;
  }
  if (!data.empty()) {
    std::string kv;
    if (readAll(data + "/kv.txt", kv)) sim.files()["kv.txt"] = kv;
  }
  mkdir(out.c_str(), 0755);
  if (steps != "none") mkdir((out + "/steps").c_str(), 0755);
  if (api > bobolua::kApiLevel) { std::fprintf(stderr, "manifest requires newer VM\n"); return 2; }
  sim.setApp(id, permissions, source, api);
  std::printf("luasim %s %dx%d app %s, system font %s\n", b->name, sim.width(), sim.height(), id.c_str(),
              systemTtf.empty() ? "none (debug: text the base font lacks is blank)" : "on");

  std::string json = "{\"steps\":[";
  int n = 0;
  uint32_t lastSerial = 0;
  const auto step = [&](const std::string& j) {
    if (j.empty()) return;
    json += (n ? ",\n" : "\n") + j;
    std::fputs(sim.lastText().c_str(), stdout);
    const bool changed = sim.frameSerial() != lastSerial;
    lastSerial = sim.frameSerial();
    if (steps == "all" || (steps == "changed" && changed)) {
      char name[32];
      std::snprintf(name, sizeof(name), "/steps/%03d.png", n);
      const auto png = sim.png();
      writeAll(out + name, png.data(), png.size());
    }
    const size_t at = j.find("\"shot\":\"");
    if (at != std::string::npos) {
      const size_t end = j.find('"', at + 8);
      const std::string shot = j.substr(at + 8, end - at - 8);
      const auto png = sim.png();
      writeAll(out + "/" + shot + ".png", png.data(), png.size());
      std::printf("  shot %s/%s.png\n", out.c_str(), shot.c_str());
    }
    ++n;
  };
  step(sim.start());
  std::stringstream ss(lines);
  std::string line;
  while (std::getline(ss, line)) step(sim.command(line));
  step(sim.stop());
  const std::string summary = sim.summary();
  json += "\n],\"summary\":" + summary + "}\n";
  writeAll(out + "/result.json", json.data(), json.size());
  if (!data.empty()) {
    const auto it = sim.files().find("kv.txt");
    if (it != sim.files().end()) writeAll(data + "/kv.txt", it->second.data(), it->second.size());
  }
  const bool ok = summary.find("\"ok\":true") != std::string::npos;
  std::printf("summary: %s\n", summary.c_str());
  return ok ? 0 : 1;
}
