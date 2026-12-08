-- luakit/testlib.lua -- HOST-ONLY test helpers for the S5 Lua apps.
--
-- Never packaged into an app: it uses io (to read sources), debug (to count VM
-- instructions) and collectgarbage (to measure heap). App modules themselves
-- are loaded through T.load(), which runs them inside a strict sandbox env that
-- mirrors what the device VM is expected to offer (see
-- app-sdk/docs/API7.md section 4): string, table, math (without random /
-- randomseed), utf8, coroutine and the safe base functions. Reading or writing
-- any other global raises, so a module that touches io/os/load/require/print
-- or leaks a global fails its tests.

local T = {}
T.root = "."
T.pass, T.fail = 0, 0
T.failures = {}
T.metrics = {}
local suite = "?"

local function fmt(v)
  if type(v) == "string" then return string.format("%q", v) end
  return tostring(v)
end

function T.suite(name) suite = name end

function T.test(name, fn)
  local ok, err = xpcall(fn, debug.traceback)
  if ok then
    T.pass = T.pass + 1
  else
    T.fail = T.fail + 1
    T.failures[#T.failures + 1] = suite .. " :: " .. name .. "\n    " .. tostring(err)
    io.write("  FAIL ", suite, " :: ", name, "\n    ", tostring(err), "\n")
  end
end

function T.ok(v, msg)
  if not v then error(msg or "expected a true value", 2) end
  return v
end

function T.eq(got, want, msg)
  if got ~= want then
    error((msg or "eq") .. ": want " .. fmt(want) .. ", got " .. fmt(got), 2)
  end
end

function T.near(got, want, tol, msg)
  tol = tol or 1e-9
  local d = math.abs(got - want)
  local scale = math.max(1, math.abs(want))
  if not (d <= tol * scale) then
    error((msg or "near") .. ": want " .. fmt(want) .. " +/- " .. tol .. ", got " .. fmt(got), 2)
  end
end

function T.same(got, want, msg)
  local function cmp(a, b, path)
    if type(a) ~= type(b) then return path .. ": type " .. type(a) .. " vs " .. type(b) end
    if type(a) ~= "table" then
      if a ~= b then return path .. ": " .. fmt(a) .. " vs " .. fmt(b) end
      return nil
    end
    for k, v in pairs(a) do
      local e = cmp(v, b[k], path .. "." .. tostring(k))
      if e then return e end
    end
    for k in pairs(b) do
      if a[k] == nil then return path .. "." .. tostring(k) .. ": missing" end
    end
    return nil
  end
  local e = cmp(got, want, "")
  if e then error((msg or "same") .. " differs at " .. e, 2) end
end

function T.raises(fn, pattern, msg)
  local ok, err = pcall(fn)
  if ok then error((msg or "raises") .. ": expected an error", 2) end
  if pattern and not tostring(err):find(pattern) then
    error((msg or "raises") .. ": error " .. fmt(tostring(err)) .. " does not match " .. pattern, 2)
  end
end

-- ---------------------------------------------------------------- sandbox --

local function copy(t, skip)
  local c = {}
  for k, v in pairs(t) do
    if not (skip and skip[k]) then c[k] = v end
  end
  return c
end

function T.sandbox_env()
  local env = {
    string = copy(string, {dump = true}),
    table = copy(table),
    math = copy(math, {random = true, randomseed = true}),
    utf8 = copy(utf8),
    coroutine = copy(coroutine),
    assert = assert, error = error, ipairs = ipairs, next = next, pairs = pairs,
    pcall = pcall, rawequal = rawequal, rawget = rawget, rawlen = rawlen,
    rawset = rawset, select = select, setmetatable = setmetatable,
    getmetatable = getmetatable, tonumber = tonumber, tostring = tostring,
    type = type, xpcall = xpcall,
  }
  return setmetatable(env, {
    __index = function(_, k) error("sandbox: read of undefined global '" .. tostring(k) .. "'", 2) end,
    __newindex = function(_, k) error("sandbox: write of global '" .. tostring(k) .. "'", 2) end,
  })
end

local function read_file(rel)
  local path = T.root .. "/" .. rel
  local f = assert(io.open(path, "rb"))
  local s = f:read("a")
  f:close()
  return s, path
end
T.read_file = read_file

-- Loads an app module (relative to the app-sdk root) inside a fresh sandbox.
function T.load(rel)
  local src, path = read_file(rel)
  local chunk, err = load(src, "@" .. rel, "t", T.sandbox_env())
  if not chunk then error("load " .. path .. ": " .. err, 2) end
  return chunk()
end

-- Static check: forbidden library use in module source (comments stripped).
local FORBIDDEN = {
  {"%f[%w_]io%s*[%.%[:]", "io library"},
  {"%f[%w_]os%s*[%.%[:]", "os library"},
  {"%f[%w_]load%s*%(", "load()"},
  {"%f[%w_]loadstring%f[^%w_]", "loadstring"},
  {"%f[%w_]loadfile%f[^%w_]", "loadfile"},
  {"%f[%w_]dofile%f[^%w_]", "dofile"},
  {"%f[%w_]require%f[^%w_]", "require"},
  {"%f[%w_]debug%s*[%.%[:]", "debug library"},
  {"%f[%w_]package%s*[%.%[:]", "package library"},
  {"%f[%w_]collectgarbage%f[^%w_]", "collectgarbage"},
  {"math%s*%.%s*random", "global math.random"},
  {"%f[%w_]print%s*%(", "print"},
  {"%f[%w_]_G%f[^%w_]", "_G"},
  {"%f[%w_]_ENV%f[^%w_]", "_ENV"},
  {"%f[%w_]global%f[^%w_]", "'global' (reserved in Lua 5.5)"},
}

function T.strip_comments(src)
  src = src:gsub("%-%-%[(=*)%[.-%]%1%]", "")
  src = src:gsub("%-%-[^\n]*", "")
  return src
end

function T.static_check(rel)
  local src = T.strip_comments((read_file(rel)))
  local bad = {}
  for _, f in ipairs(FORBIDDEN) do
    if src:find(f[1]) then bad[#bad + 1] = f[2] end
  end
  return bad
end

-- ------------------------------------------------------------ measurement --

-- Runs fn(...) with the GC stopped and a count hook. Returns
-- {instr = VM instructions (+-1000), alloc_kb = bytes allocated during the call
-- (an upper bound of its peak), retained_kb = still reachable afterwards
-- (including the results), results = table.pack(...)}.
function T.measure(fn, ...)
  collectgarbage("collect")
  collectgarbage("collect")
  local before = collectgarbage("count")
  collectgarbage("stop")
  local ticks = 0
  debug.sethook(function() ticks = ticks + 1 end, "", 1000)
  local r = table.pack(fn(...))
  debug.sethook()
  local after = collectgarbage("count")
  collectgarbage("restart")
  collectgarbage("collect")
  collectgarbage("collect")
  local retained = collectgarbage("count") - before
  return {instr = ticks * 1000, alloc_kb = after - before, retained_kb = retained, results = r}
end

-- Memory a module occupies once loaded (code + upvalues + constant tables).
function T.module_kb(rel)
  collectgarbage("collect")
  collectgarbage("collect")
  local before = collectgarbage("count")
  local m = T.load(rel)
  collectgarbage("collect")
  collectgarbage("collect")
  local kb = collectgarbage("count") - before
  return kb, m
end

function T.metric(app, name, value, unit)
  local line = string.format("METRIC %-14s %-34s %12s %s", app, name,
    math.type(value) == "float" and string.format("%.1f", value) or tostring(value), unit or "")
  T.metrics[#T.metrics + 1] = line
end

function T.summary()
  return T.pass, T.fail
end

return T
