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
