-- ==== 模块 rng_mod ====
local rng_mod = (function()
-- luakit/rng.lua -- seedable, deterministic PRNG for BoBo Lua apps (S5).
--
-- xoshiro256** seeded through splitmix64. Pure Lua 5.4/5.5: relies on 64-bit
-- integers with wrap-around arithmetic (the Lua default, and the BoBo luaconf
-- "int64 + double"). Not a cryptographic generator.
--
-- Single-file module: returns a table, creates no globals, needs no require,
-- io, os, load or math.random. Apps receive an rng object by injection, so
-- every engine is deterministic under test and never touches the global
-- math.random state.
--
--   local R = <this module>
--   local rng = R.new(seed)          -- seed: integer or string
--   rng:int(lo, hi)                  -- uniform integer in [lo, hi] (unbiased)
--   rng:int(n)                       -- uniform integer in [1, n]
--   rng:float()                      -- [0, 1)
--   rng:chance(p)                    -- true with probability p
--   rng:shuffle(t [, n])             -- Fisher-Yates, in place
--   rng:pick(t)                      -- a random element of t
--   rng:save() / R.restore(s)        -- 64-char hex state for save files

local M = {}
local Rng = {}
Rng.__index = Rng

local MAXI = math.maxinteger

local function rotl(x, k)
  return (x << k) | (x >> (64 - k))
end

-- One splitmix64 step: new state, output.
local function splitmix(s)
  s = s + 0x9E3779B97F4A7C15
  local z = s
  z = (z ~ (z >> 30)) * 0xBF58476D1CE4E5B9
  z = (z ~ (z >> 27)) * 0x94D049BB133111EB
  return s, z ~ (z >> 31)
end

local function seed_int(seed)
  local t = math.type(seed)
  if t == "integer" then return seed end
  if t == "float" then
    local i = math.tointeger(seed)
    if i then return i end
    return (string.unpack("<i8", string.pack("<d", seed)))
  end
  if type(seed) == "string" then
    local h = 0xcbf29ce484222325 -- FNV-1a 64
    for i = 1, #seed do
      h = (h ~ string.byte(seed, i)) * 0x100000001B3
    end
    return h
  end
  error("rng: seed must be an integer or a string", 3)
end

function M.new(seed)
  local s = seed_int(seed == nil and 0 or seed)
  local a, b, c, d
  s, a = splitmix(s)
  s, b = splitmix(s)
  s, c = splitmix(s)
  s, d = splitmix(s)
  if a == 0 and b == 0 and c == 0 and d == 0 then a = 1 end
  return setmetatable({a, b, c, d}, Rng)
end

-- Next raw 64-bit integer (any sign).
function Rng:next()
  local s0, s1, s2, s3 = self[1], self[2], self[3], self[4]
  local result = rotl(s1 * 5, 7) * 9
  local t = s1 << 17
  s2 = s2 ~ s0
  s3 = s3 ~ s1
  s1 = s1 ~ s2
  s0 = s0 ~ s3
  s2 = s2 ~ t
  s3 = rotl(s3, 45)
  self[1], self[2], self[3], self[4] = s0, s1, s2, s3
  return result
end

function Rng:int(lo, hi)
  if hi == nil then lo, hi = 1, lo end
  if math.type(lo) ~= "integer" or math.type(hi) ~= "integer" or lo > hi then
    error("rng:int needs integers lo <= hi", 2)
  end
  local n = hi - lo + 1
  if n <= 0 then error("rng:int range too large", 2) end
  local rem = (MAXI % n + 1) % n -- 2^63 mod n
  local limit = MAXI - rem
  while true do
    local r = self:next() >> 1 -- 0 .. 2^63-1
    if r <= limit then return lo + r % n end
  end
end

function Rng:float()
  return (self:next() >> 11) * (1.0 / 9007199254740992.0)
end

function Rng:chance(p)
  return self:float() < p
end

function Rng:shuffle(t, n)
  n = n or #t
  for i = n, 2, -1 do
    local j = self:int(1, i)
    t[i], t[j] = t[j], t[i]
  end
  return t
end

function Rng:pick(t)
  local n = #t
  if n == 0 then return nil end
  return t[self:int(1, n)]
end

function Rng:save()
  return string.format("%016x%016x%016x%016x", self[1], self[2], self[3], self[4])
end

function M.restore(s)
  if type(s) ~= "string" or #s ~= 64 or s:find("[^0-9a-fA-F]") then return nil, "bad rng state" end
  local v = {}
  for i = 1, 4 do
    v[i] = tonumber("0x" .. s:sub(i * 16 - 15, i * 16))
    if math.type(v[i]) ~= "integer" then return nil, "bad rng state" end
  end
  if v[1] == 0 and v[2] == 0 and v[3] == 0 and v[4] == 0 then return nil, "bad rng state" end
  return setmetatable(v, Rng)
end

M.Rng = Rng
return M
end)()

-- ==== 模块 engine ====
local engine = (function()
-- game-2048/engine.lua -- 2048 rules, UI-independent (S5 M1).
--
-- Single-file module (no require, no globals, no io/os/load). Randomness comes
-- from an injected rng object with rng:int(lo, hi) (luakit/rng.lua).
--
-- Board: g.cells[1..n*n], row-major from the top-left, 0 = empty, otherwise
-- the tile value (2, 4, 8, ...). M.move() returns the indices whose value
-- changed so the UI can repaint (and partially refresh) only those tiles.

local M = {}

M.WIN = 2048
M.DIRS = {left = true, right = true, up = true, down = true}

function M.new(n)
  n = n or 4
  local cells = {}
  for i = 1, n * n do cells[i] = 0 end
  return {n = n, cells = cells, score = 0, best = 0, moves = 0, won = false, over = false}
end

-- Puts a 2 (90 %) or a 4 (10 %) on a random empty cell. Returns index, value
-- or nil when the board is full.
function M.spawn(g, rng)
  local cells = g.cells
  local empties, k = {}, 0
  for i = 1, #cells do
    if cells[i] == 0 then
      k = k + 1
      empties[k] = i
    end
  end
  if k == 0 then return nil end
  local idx = empties[rng:int(1, k)]
  local v = rng:int(1, 10) == 1 and 4 or 2
  cells[idx] = v
  return idx, v
end

function M.start(rng, n, best)
  local g = M.new(n)
  g.best = best or 0
  M.spawn(g, rng)
  M.spawn(g, rng)
  return g
end

-- Slides one line toward its first element. Each tile merges at most once
-- per move ([2,2,2,2] -> [4,4,0,0], [2,2,4,0] -> [4,4,0,0]).
-- Returns a new line, the score gained and whether anything moved.
function M.slide_line(line, n)
  n = n or #line
  local out, gained, k, pending = {}, 0, 0, 0
  for i = 1, n do
    local v = line[i]
    if v ~= 0 then
      if pending == v then
        k = k + 1
        out[k] = v * 2
        gained = gained + v * 2
        pending = 0
      else
        if pending ~= 0 then
          k = k + 1
          out[k] = pending
        end
        pending = v
      end
    end
  end
  if pending ~= 0 then
    k = k + 1
    out[k] = pending
  end
  for i = k + 1, n do out[i] = 0 end
  local moved = false
  for i = 1, n do
    if out[i] ~= line[i] then
      moved = true
      break
    end
  end
  return out, gained, moved
end

-- Cell index of position i (1 = the edge tiles move toward) on row/column k.
local function line_index(n, dir, k, i)
  if dir == "left" then return (k - 1) * n + i end
  if dir == "right" then return (k - 1) * n + (n - i + 1) end
  if dir == "up" then return (i - 1) * n + k end
  return (n - i) * n + k -- down
end

function M.can_move(g)
  local n, c = g.n, g.cells
  for r = 0, n - 1 do
    for col = 1, n do
      local i = r * n + col
      local v = c[i]
      if v == 0 then return true end
      if col < n and c[i + 1] == v then return true end
      if r < n - 1 and c[i + n] == v then return true end
    end
  end
  return false
end

function M.max_tile(g)
  local m = 0
  for i = 1, #g.cells do
    if g.cells[i] > m then m = g.cells[i] end
  end
  return m
end

-- Applies a move. Returns false when nothing moves (no tile spawns), else
-- true and {changed = {cell indices}, gained = n, spawned = index|nil,
-- just_won = bool}. `changed` lists, once each and in index order, exactly
-- the cells whose value differs from before the move (spawn included), so
-- the UI repaints only those tiles.
function M.move(g, dir, rng)
  if not M.DIRS[dir] then error("2048: bad direction " .. tostring(dir), 2) end
  if g.over then return false end
  local n, cells = g.n, g.cells
  local before = {}
  for i = 1, n * n do before[i] = cells[i] end
  local gained_total, moved_any = 0, false
  local line, idx = {}, {}
  for k = 1, n do
    for i = 1, n do
      idx[i] = line_index(n, dir, k, i)
      line[i] = cells[idx[i]]
    end
    local out, gained, moved = M.slide_line(line, n)
    if moved then
      moved_any = true
      gained_total = gained_total + gained
      for i = 1, n do cells[idx[i]] = out[i] end
    end
  end
  if not moved_any then return false end
  g.score = g.score + gained_total
  if g.score > g.best then g.best = g.score end
  g.moves = g.moves + 1
  local spawned = M.spawn(g, rng)
  local changed = {}
  for i = 1, n * n do
    if cells[i] ~= before[i] then changed[#changed + 1] = i end
  end
  local just_won = false
  if not g.won and M.max_tile(g) >= M.WIN then
    g.won = true
    just_won = true
  end
  g.over = not M.can_move(g)
  return true, {changed = changed, gained = gained_total, spawned = spawned, just_won = just_won}
end

-- Save format (fits one app.<id> value, <= 2048 B):
-- "2048v1;n;score;best;moves;won;c1,c2,...". About 60-110 bytes for 4x4.
function M.encode(g)
  return string.format("2048v1;%d;%d;%d;%d;%d;%s", g.n, g.score, g.best, g.moves,
    g.won and 1 or 0, table.concat(g.cells, ","))
end

local function is_tile(v)
  if v == 0 then return true end
  if v < 2 or v > (1 << 20) then return false end
  return v & (v - 1) == 0
end

function M.decode(s)
  if type(s) ~= "string" or #s > 2048 then return nil, "bad save" end
  local n, score, best, moves, won, list = s:match("^2048v1;(%d+);(%d+);(%d+);(%d+);([01]);([%d,]+)$")
  if not n then return nil, "bad save" end
  n = math.tointeger(tonumber(n))
  if not n or n < 3 or n > 6 then return nil, "bad size" end
  local g = M.new(n)
  local i = 0
  for v in list:gmatch("%d+") do
    i = i + 1
    local x = math.tointeger(tonumber(v))
    if i > n * n or not x or not is_tile(x) then return nil, "bad cells" end
    g.cells[i] = x
  end
  if i ~= n * n then return nil, "bad cells" end
  g.score = math.tointeger(tonumber(score))
  g.best = math.tointeger(tonumber(best))
  g.moves = math.tointeger(tonumber(moves))
  g.won = won == "1"
  if g.best < g.score then g.best = g.score end
  g.over = not M.can_move(g)
  return g
end

return M
end)()

-- ==== 界面（K = kit）====
-- ink-2048: 合成2048 on 3x3 .. 6x6 (engine: apps/game-2048/engine.lua, the same as lua-2048).
-- Pages: home (continue / new / size / records / help) -> game (swipe or keys; undo one move) -> dialogs.
-- Keys: up / down move up / down, long up = left, long down = right. Only changed tiles are refreshed.
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

local SIZES = {3, 4, 5, 6}
local st = {size = 4, rec = {}}  -- rec[n] = {best=, top=, games=}
local g, rng, undo, wonseen
local Game, Home = {}, {}
local cells, status = {}, nil

local function rec(n)
  st.rec[n] = st.rec[n] or {best = 0, top = 0, games = 0}
  return st.rec[n]
end

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.over then
    bobo.state.set("g", E.encode(g))
    if undo then bobo.state.set("u", undo) else bobo.state.delete("u") end
  else
    bobo.state.delete("g")
    bobo.state.delete("u")
  end
end

local function new_game()
  local r = rec(st.size)
  g = E.start(rng, st.size, r.best)
  r.games = r.games + 1
  undo = nil
  save()
end

local function geo()
  local n = g.n
  local top = K.top + K.lh.title + px(24)
  local bottom = K.bottom - K.btn_h - px(24)
  local gap = px(n >= 5 and 6 or 8)
  local side = math.min(K.cw, bottom - top)
  local cell = (side - gap * (n + 1)) // n
  side = cell * n + gap * (n + 1)
  return K.x0 + (K.w - side) // 2, top + (bottom - top - side) // 2, cell, gap, side
end

local function paint_tile(it)
  local v = g.cells[it.i]
  local r = px(8)
  if v == 0 then
    c.fill(it.x, it.y, it.w, it.h, "light", r)
    return
  end
  local s = tostring(v)
  local font = (#s <= 3 and it.w >= px(90)) and "digits_large" or "digits"
  if c.measure(s, font) > it.w - px(8) then font = "body" end
  local dark = v >= 8
  if dark then c.fill(it.x, it.y, it.w, it.h, "black", r) else c.rect(it.x, it.y, it.w, it.h, {width = px(3), radius = r}) end
  c.text(it.x, it.y + (it.h - K.lh[font]) // 2, s, {font = font, bold = true, w = it.w, align = "center", ink = dark and "white" or "black"})
end

local function paint_status(it)
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, "分数 " .. g.score .. "     最高 " .. g.best,
         {font = "title", bold = true, w = it.w, align = "center"})
end

local function finish(title)
  local r = rec(g.n)
  local top = E.max_tile(g)
  r.best, r.top = math.max(r.best, g.score), math.max(r.top, top)
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = title, text = "分数 " .. g.score .. "，最大的数 " .. top, cancel = leave,
           buttons = {{text = "返回", on = leave}, {text = "再来一局", primary = true, on = function() new_game() end}}}
end

local function move(dir)
  local before = E.encode(g)
  local ok, info = E.move(g, dir, rng)
  if not ok then return end
  undo = before
  local list = {status}
  for _, i in ipairs(info.changed) do list[#list + 1] = cells[i] end
  K.repaint(list)
  local r = rec(g.n)
  r.best, r.top = math.max(r.best, g.score), math.max(r.top, E.max_tile(g))
  if g.over then return finish("没有可以移动的了") end
  save()
  if info.just_won then
    K.dialog{title = "合成 2048 了！", text = "还可以继续，看能合成多大的数。",
             buttons = {{text = "新一局", on = function() new_game() end}, {text = "继续", primary = true}}}
  end
end

Game.title = "合成2048"
Game.draw = function()
  local x0, y0, cell, gap, side = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(8), paint = paint_status}
  c.rect(x0, y0, side, side, {width = px(2), radius = px(12)})
  for i = 1, g.n * g.n do
    local r, col = (i - 1) // g.n, (i - 1) % g.n
    cells[i] = K.add{id = "tile", idx = i, i = i, x = x0 + gap + col * (cell + gap), y = y0 + gap + r * (cell + gap),
                     w = cell, h = cell, paint = paint_tile}
  end
  K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
    {id = "undo", text = "撤销一步", dim = not undo, on = function()
      if not undo then return end
      local best = g.best
      g, undo = E.decode(undo), nil
      g.best = math.max(best, g.best)
      save()
      K.render()
    end},
    {id = "restart", text = "重开", on = function()
      K.dialog{title = "重开一局？", text = "当前分数 " .. g.score .. " 会清除。",
               buttons = {{text = "取消"}, {text = "重开", primary = true, on = function() new_game() end}}}
    end},
  })
end
Game.swipe = function(_, e)
  move(e.dir)
  return true
end
Game.key = function(_, e)
  move(e.key == "up" and (e.long and "left" or "up") or (e.long and "right" or "down"))
  return true
end

local function help()
  return K.help("规则", {
    "在盘面上向上、下、左、右滑动，所有数字一起移动，相同的两个数字会合成一个。每步之后会出现一个新的 2 或 4。",
    "合成 2048 就算成功，之后还可以继续。没有空位也没有可合并的数字时，这一局结束。",
    "按键：上 / 下键向上 / 下移，长按上键向左、长按下键向右。“撤销一步”可以退回上一步。",
    "3×3 很紧张，6×6 空间更大，各个大小分别记最高分。退出后再进来会回到这一局。",
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for _, n in ipairs(SIZES) do
      local r = st.rec[n]
      rows[#rows + 1] = {text = n .. "×" .. n, sub = r and ("共 " .. r.games .. " 局 · 最大的数 " .. r.top) or "还没有记录",
                         detail = r and tostring(r.best) or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

-- Home card: the game in progress (or a sample snake of tiles) and the records of the chosen size.
local function sample(n)
  local t = {}
  for i = 1, n * n do t[i] = 0 end
  local k = 0
  for r = 0, 1 do
    for j = 0, n - 1 do
      local col = r == 0 and j or n - 1 - j
      k = k + 1
      if k <= 10 then t[r * n + col + 1] = 1 << (12 - k) end
    end
  end
  t[n * n - 1], t[n * (n - 1) + 1] = 2, 4
  return t
end

local function mini_tile(v, x, y, s)
  local r = math.max(2, s // 8)
  if v == 0 then return c.fill(x, y, s, s, "light", r) end
  local dark = v >= 8
  if dark then c.fill(x, y, s, s, "black", r) else c.rect(x, y, s, s, {width = math.max(1, s // 20), radius = r}) end
  local txt = tostring(v)
  local font = K.num_font(s - 2, s - math.max(4, s // 8), {txt})
  if font == "body" then
    font = nil
    for _, f in ipairs({"body", "small"}) do
      if not font and K.lh[f] <= s and c.measure(txt, f) <= s - 2 then font = f end
    end
  end
  if font then
    c.text(x, y + (s - K.lh[font]) // 2, txt, {font = font, w = s, align = "center", ink = dark and "white" or "black"})
  end
end

local function home_card(x, y, w, h)
  local live = g and not g.over
  local n = live and g.n or st.size
  local cells = live and g.cells or sample(n)
  local r = st.rec[n] or {best = 0, top = 0, games = 0}
  K.card(x, y, w, h, function(px0, py0, pw, ph)
    K.mini_grid(px0, py0, pw, ph, n, n, function(i, cx, cy, s) mini_tile(cells[i], cx, cy, s) end, math.max(2, px(4)))
  end, {{tostring(math.max(r.best, live and g.score or 0)), n .. "×" .. n .. " 最高分"},
        {tostring(r.top), "最大的数"}, {tostring(r.games), "局数"}})
end

Home.title = "合成2048"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local labels, sel = {}, 1
  for i, n in ipairs(SIZES) do
    labels[i] = n .. "×" .. n
    if n == st.size then sel = i end
  end
  K.menu{
    cont = g and not g.over and ("继续  " .. g.n .. "×" .. g.n .. " · " .. g.score .. " 分"),
    on_cont = function() K.go(Game) end,
    on_new = function() new_game(); K.go(Game) end,
    card = home_card,
    settings = {{label = "盘面大小", labels = labels, sel = sel, id = "size",
                 pick = function(i) st.size = SIZES[i]; save(); K.render() end}},
    rows = {{id = "records", text = "最高分", on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    local s = bobo.state.get("g")
    g = s and E.decode(s)
    undo = bobo.state.get("u")
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
