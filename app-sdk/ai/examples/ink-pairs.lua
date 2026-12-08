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
-- memory-match/engine.lua -- 记忆翻牌 (pairs), turn-based for e-ink (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. The deck is
-- shuffled with an injected rng (rng:int / rng:shuffle, luakit/rng.lua).
--
-- No timed flip-back (e-ink): a mismatched pair stays face up until the next
-- tap, which first turns it down again and then handles the tap. Every call
-- returns the cards whose face changed, for partial refresh.

local M = {}

local DOWN, UP, DONE = 0, 1, 2
M.DOWN, M.UP, M.DONE = DOWN, UP, DONE

M.SIZES = {
  small = {rows = 4, cols = 4}, -- 8 pairs
  medium = {rows = 5, cols = 4}, -- 10 pairs (3.97" portrait)
  large = {rows = 6, cols = 6}, -- 18 pairs (4.7")
}

-- Shuffled deck of `pairs` symbol ids (1..pairs), each twice.
function M.new_deck(pairs, rng)
  local deck = {}
  for s = 1, pairs do
    deck[2 * s - 1] = s
    deck[2 * s] = s
  end
  rng:shuffle(deck, 2 * pairs)
  return deck
end

function M.new_game(rows, cols, rng)
  if (rows * cols) % 2 ~= 0 or rows * cols < 4 then error("memory: need an even card count >= 4", 2) end
  local n = rows * cols
  local g = {rows = rows, cols = cols, deck = M.new_deck(n // 2, rng), face = {},
    first = nil, shown = nil, moves = 0, found = 0, misses = 0, done = false}
  for i = 1, n do g.face[i] = DOWN end
  return g
end

-- Tap card i. Returns result, changed:
-- "first"    first card of a pair turned up
-- "match"    second card matches (both stay up as found)
-- "miss"     second card differs (both stay up until the next tap)
-- "won"      the last pair was found
-- "ignored"  card already up / found, or game over
function M.flip(g, i)
  local changed = {}
  if g.done or i < 1 or i > #g.deck then return "ignored", changed end
  if g.shown then -- turn the last mismatched pair down first
    for _, j in ipairs(g.shown) do
      g.face[j] = DOWN
      changed[#changed + 1] = j
    end
    g.shown = nil
  end
  if g.face[i] ~= DOWN then return "ignored", changed end
  g.face[i] = UP
  changed[#changed + 1] = i
  if not g.first then
    g.first = i
    return "first", changed
  end
  local a = g.first
  g.first = nil
  g.moves = g.moves + 1
  if g.deck[a] == g.deck[i] then
    g.face[a], g.face[i] = DONE, DONE
    g.found = g.found + 1
    if g.found * 2 == #g.deck then
      g.done = true
      return "won", changed
    end
    return "match", changed
  end
  g.misses = g.misses + 1
  g.shown = {a, i}
  return "miss", changed
end

-- Stars 1..3 from the moves used (perfect memory = pairs moves).
function M.rating(g)
  local pairs = #g.deck // 2
  if g.moves <= pairs + pairs // 2 then return 3 end
  if g.moves <= pairs * 2 then return 2 end
  return 1
end

-- Save: "mmv1;rows;cols;moves;misses;<deck as base-36 chars>;<faces 0/1/2>;first;shown"
local B36 = "0123456789abcdefghijklmnopqrstuvwxyz"
function M.encode(g)
  local d, f = {}, {}
  for i = 1, #g.deck do
    d[i] = B36:sub(g.deck[i] + 1, g.deck[i] + 1)
    f[i] = g.face[i]
  end
  local shown = g.shown and (g.shown[1] .. "," .. g.shown[2]) or ""
  return string.format("mmv1;%d;%d;%d;%d;%s;%s;%d;%s", g.rows, g.cols, g.moves, g.misses,
    table.concat(d), table.concat(f), g.first or 0, shown)
end

function M.decode(s)
  if type(s) ~= "string" then return nil, "bad save" end
  local rows, cols, moves, misses, deck, faces, first, shown =
    s:match("^mmv1;(%d+);(%d+);(%d+);(%d+);([0-9a-z]+);([012]+);(%d+);([%d,]*)$")
  if not rows then return nil, "bad save" end
  rows, cols = tonumber(rows), tonumber(cols)
  local n = rows * cols
  if n % 2 ~= 0 or #deck ~= n or #faces ~= n or n > 72 then return nil, "bad size" end
  local g = {rows = rows, cols = cols, deck = {}, face = {}, moves = tonumber(moves),
    misses = tonumber(misses), found = 0, first = nil, shown = nil, done = false}
  local count = {}
  for i = 1, n do
    local v = B36:find(deck:sub(i, i), 1, true) - 1
    g.deck[i] = v
    count[v] = (count[v] or 0) + 1
    g.face[i] = faces:byte(i) - 48
  end
  for v, c in pairs(count) do
    if c ~= 2 or v < 1 or v > n // 2 then return nil, "bad deck" end
  end
  local done = 0
  for i = 1, n do if g.face[i] == DONE then done = done + 1 end end
  g.found = done // 2
  g.done = g.found * 2 == n
  first = tonumber(first)
  if first > 0 then g.first = first end
  local a, b = shown:match("^(%d+),(%d+)$")
  if a then g.shown = {tonumber(a), tonumber(b)} end
  return g
end

return M
end)()

-- ==== 界面（K = kit）====
-- ink-pairs: 记忆配对 (engine: apps/memory-match/engine.lua). Pages: home (continue / new / deck size / records /
-- help) -> game -> result dialog. A mismatched pair stays face up until the next tap (no timers on e-ink).
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

-- 18 symbols, 8 x 8 bits each (1 = ink), drawn scaled.
local SYM = {
  "\x66\xFF\xFF\xFF\x7E\x3C\x18\x00", "\x18\x3C\x7E\xFF\x7E\x3C\x18\x00", "\xFF\x81\x81\x81\x81\x81\x81\xFF",
  "\x3C\x7E\xFF\xFF\xFF\xFF\x7E\x3C", "\x3C\x42\x81\x81\x81\x81\x42\x3C", "\x18\x18\x3C\x3C\x7E\x7E\xFF\xFF",
  "\x18\x18\x18\xFF\xFF\x18\x18\x18", "\xC3\xE7\x7E\x3C\x3C\x7E\xE7\xC3", "\x18\x18\xFF\x7E\x3C\x7E\x66\x81",
  "\x3C\x70\xE0\xE0\xE0\xE0\x70\x3C", "\x18\x3C\x7E\xFF\x18\x18\x18\x18", "\x00\x7E\x7E\x7E\x7E\x7E\x7E\x00",
  "\xAA\x55\xAA\x55\xAA\x55\xAA\x55", "\xFF\x00\xFF\x00\xFF\x00\xFF\x00", "\xFF\x7E\x3C\x18\x18\x3C\x7E\xFF",
  "\x18\x3C\x7E\xFF\x81\x81\x99\xFF", "\xFF\xFF\x18\x18\x18\x18\x18\x18", "\x3C\x42\xA5\x81\xA5\x99\x42\x3C",
}
local SIZES = {{"small", "4×4", 8}, {"medium", "5×4", 10}, {"large", "6×6", 18}}
local st = {size = 1, rec = {}}  -- rec[size] = {moves=, wins=, stars=}
local g, rng, last
local Game, Home = {}, {}
local cards, status = {}, nil

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then
    bobo.state.set("g", E.encode(g))
    bobo.state.set("ms", g.ms)
  else
    bobo.state.delete("g")
  end
end

local function new_game()
  local s = E.SIZES[SIZES[st.size][1]]
  g = E.new_game(s.rows, s.cols, rng)
  g.ms, last = 0, bobo.time.ms()
  bobo.log("deck " .. table.concat(g.deck, ","))
  save()
end

local function geo()
  local top = K.top + K.lh.title + px(20)
  local bottom = K.bottom - K.btn_h - px(20)
  local gap = px(8)
  local cw = (K.cw - gap * (g.cols - 1)) // g.cols
  local ch = math.min((bottom - top - gap * (g.rows - 1)) // g.rows, cw * 4 // 3)
  local h = ch * g.rows + gap * (g.rows - 1)
  return K.x0 + (K.w - (cw * g.cols + gap * (g.cols - 1))) // 2, top + (bottom - top - h) // 2, cw, ch, gap
end

local function paint_card(it, f)
  local face, r = g.face[it.i], px(8)
  if face == E.DOWN then
    c.fill(it.x, it.y, it.w, it.h, "black", r)
    c.rect(it.x + px(5), it.y + px(5), it.w - px(10), it.h - px(10), {width = px(2), radius = px(5), ink = "white"})
    if f then K.ring(it.x, it.y, it.w, it.h, true) end
    return
  end
  c.rect(it.x, it.y, it.w, it.h, {width = face == E.UP and px(4) or 1, radius = r, ink = face == E.UP and "black" or "dark"})
  local scale = math.max(1, math.min(it.w, it.h) * 6 // 10 // 8)
  c.bitmap(SYM[g.deck[it.i]], 8, 8, it.x + (it.w - 8 * scale) // 2, it.y + (it.h - 8 * scale) // 2, {scale = scale})
  if f then K.ring(it.x, it.y, it.w, it.h) end
end

local function paint_status(it)
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, "步数 " .. g.moves .. "     已配对 " .. g.found .. " / " .. #g.deck // 2,
         {font = "title", w = it.w, align = "center"})
end

local function won()
  g.done = true
  local stars = E.rating(g)
  local r = st.rec[st.size] or {moves = g.moves, wins = 0, stars = 0}
  local better = r.wins == 0 or g.moves < r.moves
  r.moves, r.wins, r.stars = math.min(r.moves, g.moves), r.wins + 1, math.max(r.stars, stars)
  st.rec[st.size] = r
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "全部配对！", cancel = leave,
           text = g.moves .. " 步，用时 " .. K.clock(g.ms // 1000) .. "，评价 " .. stars .. " / 3 星" .. (better and "。新记录！" or "。"),
           buttons = {{text = "返回", on = leave}, {text = "再来一局", primary = true, on = function() new_game() end}}}
end

local function flip(i)
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 60000)
  last = now
  local result, changed = E.flip(g, i)
  local list = {status}
  for _, j in ipairs(changed) do list[#list + 1] = cards[j] end
  K.repaint(list)
  if result == "won" then won() else save() end
end

Game.title = "记忆配对"
Game.draw = function()
  local x0, y0, cw, ch, gap = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(8), paint = paint_status}
  for i = 1, #g.deck do
    local r, col = (i - 1) // g.cols, (i - 1) % g.cols
    cards[i] = K.add{id = "card", idx = i, i = i, x = x0 + col * (cw + gap), y = y0 + r * (ch + gap), w = cw, h = ch,
                     paint = paint_card, on = function(it) flip(it.i) end}
  end
  K.button{id = "restart", x = K.cx, y = K.bottom - K.btn_h, w = K.cw, text = "重开一局", on = function()
    K.dialog{title = "重开一局？", text = "这一局的进度会清除。",
             buttons = {{text = "取消"}, {text = "重开", primary = true, on = function() new_game() end}}}
  end}
end

local function help()
  return K.help("规则", {
    "卡片背面向上。每次翻开两张：图案相同就留在桌上，不同就记住两张的位置。",
    "两张不同的卡片会一直亮着，直到你点下一张时才翻回去，不限时间。",
    "步数越短评价越高：每对只翻一次就是满分。三种卡片数分别记录最短步数。",
    K.KEYS,
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for i, s in ipairs(SIZES) do
      local r = st.rec[i]
      rows[i] = {text = s[2] .. " · " .. s[3] .. " 对", sub = r and ("完成 " .. r.wins .. " 局 · 最好 " .. r.stars .. " 星") or "还没有完成",
                 detail = r and (r.moves .. " 步") or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

-- Home card: the table in progress (or a sample with a few cards turned) and the records of the chosen deck.
local function mini_card(face, sym, x, y, w, h)
  local r = math.max(2, w // 8)
  if face == E.DOWN then
    c.fill(x, y, w, h, "black", r)
    local i = math.max(2, w // 10)
    if w >= px(24) then c.rect(x + i, y + i, w - 2 * i, h - 2 * i, {width = 1, radius = math.max(1, r - i), ink = "white"}) end
    return
  end
  c.rect(x, y, w, h, {width = face == E.UP and math.max(2, px(3)) or 1, radius = r, ink = face == E.UP and "black" or "dark"})
  local scale = math.max(1, math.min(w, h) * 6 // 10 // 8)
  c.bitmap(SYM[sym], 8, 8, x + (w - 8 * scale) // 2, y + (h - 8 * scale) // 2, {scale = scale})
end

local function home_card(x, y, w, h)
  local live = g and not g.done
  local rows, cols
  if live then rows, cols = g.rows, g.cols
  else
    local s = E.SIZES[SIZES[st.size][1]]
    rows, cols = s.rows, s.cols
  end
  local n = rows * cols
  local r = st.rec[st.size]
  K.card(x, y, w, h, function(bx, by, bw, bh)
    local gap = math.max(2, px(4))
    local cw = math.min((bw - gap * (cols - 1)) // cols, ((bh - gap * (rows - 1)) // rows) * 3 // 4)
    local ch = cw * 4 // 3
    local x0 = bx + (bw - cw * cols - gap * (cols - 1)) // 2
    local y0 = by + (bh - ch * rows - gap * (rows - 1)) // 2
    for i = 1, n do
      local face, sym
      if live then face, sym = g.face[i], g.deck[i]
      else
        -- A sample table: one found pair, one card up, the rest face down.
        sym = (i * 7) % (n // 2) + 1
        face = (i == 2 or i == n - 1) and E.DONE or (i == cols + 2 and E.UP) or E.DOWN
        if face == E.DONE then sym = 4 end
      end
      mini_card(face, sym, x0 + ((i - 1) % cols) * (cw + gap), y0 + ((i - 1) // cols) * (ch + gap), cw, ch)
    end
  end, {{r and tostring(r.moves) or "-", SIZES[st.size][2] .. " 最少步数"}, {(r and r.stars or 0) .. "/3", "最好评价"},
        {tostring(r and r.wins or 0), "完成局数"}})
end

Home.title = "记忆配对"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local labels = {}
  for i, s in ipairs(SIZES) do labels[i] = s[2] end
  K.menu{
    cont = g and not g.done and ("继续 · 已配对 " .. g.found .. " / " .. #g.deck // 2),
    on_cont = function() last = bobo.time.ms(); K.go(Game) end,
    on_new = function() new_game(); K.go(Game) end,
    card = home_card,
    settings = {{label = "卡片数", labels = labels, sel = st.size, id = "size",
                 pick = function(i) st.size = i; save(); K.render() end}},
    rows = {{id = "records", text = "记录", on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    local s = bobo.state.get("g")
    g = s and E.decode(s)
    if g then g.ms = tonumber(bobo.state.get("ms")) end
    last = bobo.time.ms()
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
