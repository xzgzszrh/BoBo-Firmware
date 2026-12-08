-- luakit/run_tests.lua -- HOST-ONLY runner for the S5 Lua app engine tests.
--
--   lua run_tests.lua <app-sdk root> [app ...]
--
-- Runs luakit/tests/*.lua and apps/<app>/tests/test_*.lua (the list below),
-- prints failures and METRIC lines, and exits non-zero on any failure.

local root = arg[1] or "."
package.path = root .. "/luakit/?.lua;" .. package.path
local T = require("testlib")
T.root = root

local APPS = {
  "game-2048", "sudoku", "minesweeper", "gomoku", "klotski", "memory-match", "game-24",
  "focus-timer", "countdown", "calculator", "unit-converter", "dice-draw", "daily-poem",
  -- luaapps2: engines written for the reworked ink-* apps, and the shared kit's pure parts
  "ink-lights", "ink-slide", "ink-nim", "ink-habits", "ink-ledger", "ink-timer",
}

local only = {}
for i = 2, #arg do only[arg[i]] = true end

local files = {}
if next(only) == nil or only.luakit then
  files[#files + 1] = {"luakit", "luakit/tests/test_rng.lua"}
end
if next(only) == nil or only.bundle then
  files[#files + 1] = {"bundle", "luakit/tests/test_bundle.lua"}
end
if next(only) == nil or only.inkapps then
  files[#files + 1] = {"inkapps", "tests/ink/test_apps.lua"}  -- every bundled ink-* main.lua, driven headless
end
for _, app in ipairs(APPS) do
  if next(only) == nil or only[app] then
    files[#files + 1] = {app, "apps/" .. app .. "/tests/test_engine.lua"}
  end
end

io.write(_VERSION, " (", math.maxinteger == 0x7fffffffffffffff and "int64" or "int32", ")\n")
local t0 = os.clock()
for _, f in ipairs(files) do
  local name, rel = f[1], f[2]
  local p0, f0 = T.pass, T.fail
  local c0 = os.clock()
  T.suite(name)
  local chunk, err = loadfile(root .. "/" .. rel)
  if not chunk then
    T.fail = T.fail + 1
    T.failures[#T.failures + 1] = name .. " :: load\n    " .. tostring(err)
    io.write("  FAIL ", name, " :: load ", tostring(err), "\n")
  else
    local ok, e = xpcall(chunk, debug.traceback, T)
    if not ok then
      T.fail = T.fail + 1
      T.failures[#T.failures + 1] = name .. " :: file\n    " .. tostring(e)
      io.write("  FAIL ", name, " :: file ", tostring(e), "\n")
    end
  end
  io.write(string.format("%-16s %4d passed %3d failed  %6.2fs\n", name, T.pass - p0, T.fail - f0, os.clock() - c0))
end

for _, m in ipairs(T.metrics) do io.write(m, "\n") end
io.write(string.format("TOTAL %d passed, %d failed (%d files, %.2fs, %s)\n",
  T.pass, T.fail, #files, os.clock() - t0, _VERSION))
os.exit(T.fail == 0 and 0 or 1)
