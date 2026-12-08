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

-- ==== 模块 nim ====
local nim = (function()
-- nim.lua: Nim against the device. Take any number of stones from one heap per turn.
-- Normal play: whoever takes the last stone wins; misere: whoever takes it loses.
-- best() is the perfect move (nil in a lost position); the casual opponent plays it half of the time.
local M = {}

M.LAYOUTS = {{1, 3, 5}, {3, 4, 5}, {1, 3, 5, 7}, {2, 4, 6}}

function M.new(layout, misere, level, ai_first)
  local g = {h = {}, layout = layout, misere = misere, level = level, turn = ai_first and "ai" or "you", hist = {}, last = nil}
  for i, v in ipairs(M.LAYOUTS[layout]) do g.h[i] = v end
  return g
end

function M.left(g)
  local k = 0
  for _, v in ipairs(g.h) do k = k + v end
  return k
end

-- Winner once the heaps are empty: "you" / "ai"; nil while stones remain.
function M.winner(g)
  if M.left(g) > 0 then return nil end
  local took_last = g.last.who
  if g.misere then return took_last == "you" and "ai" or "you" end
  return took_last
end

function M.take(g, p, k)
  if g.turn == "you" then
    local snap = {}
    for i, v in ipairs(g.h) do snap[i] = v end
    g.hist[#g.hist + 1] = snap
  end
  g.h[p] = g.h[p] - k
  g.last = {who = g.turn, p = p, k = k}
  g.turn = g.turn == "you" and "ai" or "you"
end

-- Back to before your last move (the reply goes too).
function M.undo(g)
  local snap = table.remove(g.hist)
  if not snap then return false end
  g.h, g.turn, g.last = snap, "you", nil
  return true
end

function M.best(g)
  local h = g.h
  if g.misere then
    local big, ones, bigp = 0, 0, nil
    for p, v in ipairs(h) do
      if v > 1 then big, bigp = big + 1, p elseif v == 1 then ones = ones + 1 end
    end
    if big == 0 then
      if ones % 2 == 0 then
        for p, v in ipairs(h) do if v == 1 then return p, 1 end end
      end
      return nil
    end
    if big == 1 then
      -- Leave an odd number of single stones.
      return bigp, ones % 2 == 1 and h[bigp] or h[bigp] - 1
    end
  end
  local x = 0
  for _, v in ipairs(h) do x = x ~ v end
  if x == 0 then return nil end
  for p, v in ipairs(h) do
    if v ~ x < v then return p, v - (v ~ x) end
  end
end

function M.random_move(g, rng)
  local heaps = {}
  for p, v in ipairs(g.h) do if v > 0 then heaps[#heaps + 1] = p end end
  local p = heaps[rng:int(1, #heaps)]
  return p, rng:int(1, g.h[p])
end

-- The device's move: level 2 always plays best(); level 1 half of the time. A lost position takes one stone
-- from the largest heap (it keeps the game going longest).
function M.ai(g, rng)
  if g.level == 1 and rng:int(1, 2) == 1 then return M.random_move(g, rng) end
  local p, k = M.best(g)
  if p then return p, k end
  local big = 1
  for q, v in ipairs(g.h) do if v > g.h[big] then big = q end end
  return big, 1
end

return M
end)()

-- ==== 界面（K = kit）====
-- ink-nim: 拿石子 (Nim vs the device). Pages: home (continue / new / layout / rule / opponent / who starts /
-- records / help) -> game -> result dialog. Tap a stone: it and the stones right of it are marked; "拿走" takes them.
local K, N, R = kit, nim, rng_mod
local c, px = K.c, K.px

local st = {layout = 1, misere = false, level = 1, ai_first = false, rec = {{0, 0}, {0, 0}}}
local g, rng, sel, ghost
local Game, Home = {}, {}
local stones, info, take_btn = {}, nil, nil

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then K.save("g", g) else bobo.state.delete("g") end
end

local RULE = {[false] = "最后一子要拿", [true] = "最后一子别拿"}
local LEVEL = {"新手", "高手"}

local function message()
  if g.turn == "ai" then return "电脑在想……" end
  if sel then return "拿掉第 " .. sel.p .. " 排的 " .. sel.k .. " 子？" end
  return "轮到你：点一排里的石子"
end
local function last_text()
  local l = g.last
  if not l then return RULE[g.misere] .. " · " .. LEVEL[g.level] end
  return (l.who == "ai" and "电脑" or "你") .. "从第 " .. l.p .. " 排拿掉 " .. l.k .. " 子"
end
local function paint_info(it)
  c.text(it.x, it.y, message(), {font = "title", bold = true, w = it.w, align = "center"})
  c.text(it.x, it.y + K.lh.title + px(8), last_text(), {font = "body", ink = "dark", w = it.w, align = "center"})
end

-- Stones as big as the longest pile allows, the piles spread over the free height and centred.
local function geo()
  local n = #g.h
  local most = 1
  for _, v in ipairs(N.LAYOUTS[g.layout]) do most = math.max(most, v) end
  local lw = c.measure("第 4 排", "body") + px(14)
  local gap = px(10)
  local d = math.min(px(84), (K.cw - lw) // most - gap)
  local top = K.top + K.lh.title + K.lh.body + px(30)
  local avail = K.bottom - K.btn_h - px(20) - top
  local rowh = math.min(d + px(64), avail // n)
  return lw, d, top + (avail - rowh * n) // 2, rowh, gap
end

local function paint_stone(it)
  local selected = sel and sel.p == it.p and it.j > g.h[it.p] - sel.k
  local gone = it.j > g.h[it.p]
  local r = it.w // 2
  if gone then
    if ghost and ghost.p == it.p and it.j <= g.h[it.p] + ghost.k then
      c.rect(it.x + px(6), it.y + px(6), it.w - px(12), it.h - px(12), {width = 1, ink = "dark", radius = r})
    end
  elseif selected then
    c.fill(it.x, it.y, it.w, it.h, "light", r)
    c.rect(it.x, it.y, it.w, it.h, {width = px(3), radius = r})
  else
    c.fill(it.x, it.y, it.w, it.h, "black", r)
  end
end

local function paint_take(it, f)
  it.primary = sel ~= nil
  it.dim = not sel
  it.text = sel and ("拿掉 " .. sel.k .. " 子") or "拿掉"
  K.paint_button(it, f)
end

local function heap_items(p)
  local list = {}
  for j = 1, #stones[p] do list[#list + 1] = stones[p][j] end
  return list
end

local function finish()
  local w = N.winner(g)
  g.done = true
  local r = st.rec[g.level]
  if w == "you" then r[1] = r[1] + 1 else r[2] = r[2] + 1 end
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = w == "you" and "这局你拿下了！" or "这局电脑拿下了",
           text = LEVEL[g.level] .. "：你 " .. r[1] .. " 局，电脑 " .. r[2] .. " 局", cancel = leave,
           buttons = {{text = "返回", on = leave}, {text = "再来一局", primary = true, on = function() Home.start() end}}}
end

local function move(p, k)
  local before = ghost
  ghost = nil
  N.take(g, p, k)
  if g.turn == "you" then ghost = {p = p, k = k} end
  sel = nil
  local list = heap_items(p)
  if before and before.p ~= p then for _, it in ipairs(heap_items(before.p)) do list[#list + 1] = it end end
  list[#list + 1] = info
  list[#list + 1] = take_btn
  K.repaint(list)
  if N.winner(g) then return finish() end
  save()
  if g.turn == "ai" then
    K.after(700, function()
      if K.page() == Game and g and not g.done then move(N.ai(g, rng)) end
    end)
  end
end

Game.title = "拿石子"
Game.draw = function()
  local lw, d, top, rowh, gap = geo()
  info = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + K.lh.body + px(12), paint = paint_info}
  for p = 1, #g.h do
    local y = top + (p - 1) * rowh
    c.text(K.cx, y + (d - K.lh.body) // 2, "第 " .. p .. " 排", {font = "body", ink = "dark"})
    stones[p] = {}
    local full = N.LAYOUTS[g.layout][p]
    for j = 1, full do
      stones[p][j] = K.add{id = "stone", idx = p * 10 + j, p = p, j = j, x = K.cx + lw + (j - 1) * (d + gap), y = y, w = d, h = d,
        paint = paint_stone, on = function(it)
          if g.turn ~= "you" or it.j > g.h[it.p] then return end
          local k = g.h[it.p] - it.j + 1
          local old = sel
          sel = (old and old.p == it.p and old.k == k) and nil or {p = it.p, k = k}
          local list = heap_items(it.p)
          if old and old.p ~= it.p then for _, x in ipairs(heap_items(old.p)) do list[#list + 1] = x end end
          list[#list + 1] = info
          list[#list + 1] = take_btn
          K.repaint(list)
        end}
    end
  end
  local by = K.bottom - K.btn_h
  local half = (K.cw - K.gap) // 2
  take_btn = K.button{id = "take", x = K.cx, y = by, w = half, text = "拿掉", paint = paint_take,
                      on = function() if sel and g.turn == "you" then move(sel.p, sel.k) end end}
  K.button{id = "undo", x = K.cx + half + K.gap, y = by, w = K.cw - half - K.gap, text = "撤销",
           on = function() if g.turn == "you" and N.undo(g) then sel, ghost = nil, nil; save(); K.render() end end}
end

local function help()
  return K.help("规则", {
    "几排石子，你和电脑交替拿。每次只能从一排里拿，可以拿 1 子，也可以整排拿掉。",
    "“最后一子要拿”：拿到最后一子的一方拿下这局；“最后一子别拿”：拿到最后一子的一方输。",
    "点一排里的一个石子，它和它右边的石子会被选中，再点“拿掉”。电脑刚拿掉的石子会显示成空心。",
    "“新手”常常随手拿；“高手”每步都算过。先手和石子排法会改变局面：试试 1·3·5·7 让电脑先拿。",
    K.KEYS,
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for lv = 1, 2 do
      local r = st.rec[lv]
      rows[lv] = {text = "对手：" .. LEVEL[lv], sub = "共 " .. (r[1] + r[2]) .. " 局", detail = r[1] .. " : " .. r[2], on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

Home.start = function()
  g = N.new(st.layout, st.misere, st.level, st.ai_first)
  sel, ghost = nil, nil
  save()
  if K.page() ~= Game then K.go(Game) else K.render() end
  if g.turn == "ai" then K.after(700, function() if K.page() == Game and g then move(N.ai(g, rng)) end end) end
  return true
end
-- Home card: the piles in play (or the chosen layout) and the score against each opponent.
local function home_card(x, y, w, h)
  local live = g and not g.done
  local full = N.LAYOUTS[live and g.layout or st.layout]
  K.card(x, y, w, h, function(bx, by, bw, bh)
    local rows, most = #full, 0
    for _, v in ipairs(full) do most = math.max(most, v) end
    local gap = math.max(3, px(8))
    local d = math.min((bw - gap * (most - 1)) // most, (bh - gap * (rows - 1)) // rows, px(64))
    local y0 = by + (bh - d * rows - gap * (rows - 1)) // 2
    for p, cnt in ipairs(full) do
      local left = live and g.h[p] or cnt
      local x0 = bx + (bw - d * cnt - gap * (cnt - 1)) // 2
      for j = 1, cnt do
        local sx, sy = x0 + (j - 1) * (d + gap), y0 + (p - 1) * (d + gap)
        if j <= left then c.fill(sx, sy, d, d, "black", d // 2)
        else c.rect(sx, sy, d, d, {width = 1, radius = d // 2, ink = "dark"}) end
      end
    end
  end, {{st.rec[1][1] .. ":" .. st.rec[1][2], "对新手"}, {st.rec[2][1] .. ":" .. st.rec[2][2], "对高手"}})
end

Home.title = "拿石子"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local layouts = {}
  for i, l in ipairs(N.LAYOUTS) do layouts[i] = table.concat(l, "·") end
  local function set(k, v) st[k] = v; save(); K.render() end
  local y = K.menu{
    cont = g and not g.done and ("继续 · 还剩 " .. N.left(g) .. " 子"),
    on_cont = function() K.go(Game) end,
    on_new = Home.start,
    card = home_card,
    settings = {{label = "石子排法", labels = layouts, sel = st.layout, id = "layout", pick = function(i) set("layout", i) end}},
    cycles = {
      {label = "规则", labels = {RULE[false], RULE[true]}, sel = st.misere and 2 or 1, id = "rule",
       pick = function(i) set("misere", i == 2) end},
      {label = "对手", labels = LEVEL, sel = st.level, id = "level", pick = function(i) set("level", i) end},
      {label = "先手", labels = {"你先拿", "电脑先拿"}, sel = st.ai_first and 2 or 1, id = "first",
       pick = function(i) set("ai_first", i == 2) end},
    },
    rows = {{id = "records", text = "记录", on = function() K.go(records()) end}},
  }
  return y
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    g = K.load("g")
    K.open(g and st.page == "game" and {Home, Game} or {Home})
    if g and g.turn == "ai" and K.page() == Game then K.after(700, function() move(N.ai(g, rng)) end) end
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
