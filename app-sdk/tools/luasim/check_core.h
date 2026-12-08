#pragma once
// Static check of a light app's main.lua (app-sdk/ai/CHECKER.md). Runs checker/checker.lua inside a plain
// Lua state of the firmware's own Lua 5.5 (lib/BoboLua/lua): the syntax check is the device's parser itself
// (load(..., "t")), the rest (bobo.* names / arguments from lua-api.json, permissions, sandbox, globals,
// budgets, glyphs) is the checker's analysis. Pure function: no files, no clock.
#include <string>

namespace luasim {

// manifestJson: app.json text ("{}" when unknown). apiJson: lua-api.json text, "" = the copy built in.
// Returns the JSON report {"ok":..,"issues":[..],"summary":{..}}.
std::string checkSource(const std::string& source, const std::string& manifestJson, const std::string& apiJson);

}  // namespace luasim
