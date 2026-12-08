-- luakit/bundle.lua -- HOST-ONLY: turns an app's modules into ONE Lua chunk.
--
-- API 7 (S3 draft, app-sdk/docs/API7.md section 1) loads a single main.lua
-- of at most 64 KiB and offers no module loading. S5 modules are written as
-- single-file modules (a chunk that returns a table, no require, no
-- globals), so a bundle is just each module wrapped in a function:
--
--   local M_rng = (function() <rng.lua> end)()
--   local M_engine = (function() <engine.lua> end)()
--   ... UI code using M_engine / M_rng ...
--
-- bundle(root, {{"rng", "luakit/rng.lua"}, {"engine", "apps/x/engine.lua"}},
--        {strip = true}) returns the source text; `strip` removes comments
-- and blank lines (the modules keep "--" out of string literals so this is
-- safe; the bundle test loads and runs the stripped result to prove it).

local B = {}

local function read(path)
  local f = assert(io.open(path, "rb"))
  local s = f:read("a")
  f:close()
  return s
end

function B.strip(src)
  src = src:gsub("%-%-%[(=*)%[.-%]%1%]", "")
  local out = {}
  for line in (src .. "\n"):gmatch("([^\n]*)\n") do
    -- a line comment that starts outside a long string; long strings in our
    -- data files (poems) contain no "--"
    local code = line:gsub("%s*%-%-[^\n]*$", "")
    code = code:gsub("%s+$", "")
    if code:find("%S") then out[#out + 1] = code end
  end
  return table.concat(out, "\n")
end

function B.bundle(root, modules, opts)
  opts = opts or {}
  local parts = {"-- bundled by luakit/bundle.lua", "local M = {}"}
  for _, m in ipairs(modules) do
    local src = read(root .. "/" .. m[2])
    if opts.strip then src = B.strip(src) end
    parts[#parts + 1] = "M[" .. string.format("%q", m[1]) .. "] = (function()\n" .. src .. "\nend)()"
  end
  parts[#parts + 1] = "return M"
  return table.concat(parts, "\n")
end

-- Module lists per app (what main.lua would carry besides its UI code).
B.APPS = {
  ["game-2048"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/game-2048/engine.lua"}},
  ["sudoku"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/sudoku/engine.lua"}},
  ["minesweeper"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/minesweeper/engine.lua"}},
  ["gomoku"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/gomoku/engine.lua"}},
  ["klotski"] = {{"engine", "apps/klotski/engine.lua"}, {"levels", "apps/klotski/levels.lua"}},
  ["memory-match"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/memory-match/engine.lua"}},
  ["game-24"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/game-24/engine.lua"}},
  ["focus-timer"] = {{"engine", "apps/focus-timer/engine.lua"}},
  ["countdown"] = {{"engine", "apps/countdown/engine.lua"}},
  ["calculator"] = {{"engine", "apps/calculator/engine.lua"}},
  ["unit-converter"] = {{"engine", "apps/unit-converter/engine.lua"}},
  ["dice-draw"] = {{"rng", "luakit/rng.lua"}, {"engine", "apps/dice-draw/engine.lua"}},
  ["daily-poem"] = {{"engine", "apps/daily-poem/engine.lua"}, {"poems", "apps/daily-poem/poems.lua"}},
}

return B
