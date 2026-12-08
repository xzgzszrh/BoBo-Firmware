-- ink-slide: 数字推盘 (sliding tiles). Pages: home (continue / new / size / records / help) -> game -> solved dialog.
-- Tap any tile in the blank's row or column to push the whole line; swipe or keys move one tile.
local K, S, R = kit, slide, rng_mod
local c, px = K.c, K.px

local SIZES = {3, 4, 5}
local st = {size = 3, rec = {}}  -- rec[n] = {moves=, ms=, wins=}
local g, rng, last
local Game, Home = {}, {}
local cells, status = {}, nil

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then K.save("g", g) else bobo.state.delete("g") end
end

local function new_game()
  g = S.new(st.size, rng)
  g.ms, last = 0, bobo.time.ms()
  bobo.log("deal " .. table.concat(g.t, ","))
  save()
end

local function help()
  return K.help("规则", {
    "把数字按 1、2、3…… 从左到右、从上到下排好，空格留在右下角。",
    "点空格所在行或列上的任一数字，这一排会整体推向空格；也可以在盘面上滑动，让空格旁的数字移过去。",
    "按键：上 / 下键让空格下方 / 上方的数字移动，长按上键向左、长按下键向右。归位的数字显示为黑底。",
    "3×3 就是经典的“八数码”。退出后再进来会回到这一盘。",
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for _, n in ipairs(SIZES) do
      local r = st.rec[n]
      rows[#rows + 1] = {text = n .. "×" .. n, sub = r and ("完成 " .. r.wins .. " 局 · 最快 " .. K.clock(r.ms // 1000)) or "还没有完成",
                         detail = r and ("最短 " .. r.moves .. " 步") or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

local function geo()
  local n = g.n
  local top = K.top + K.lh.title + px(24)
  local bottom = K.bottom - K.btn_h - px(24)
  local gap = px(8)
  local side = math.min(K.cw, bottom - top)
  local cell = (side - gap * (n - 1)) // n
  side = cell * n + gap * (n - 1)
  return K.x0 + (K.w - side) // 2, top + (bottom - top - side) // 2, cell, gap
end

local function paint_tile(it)
  local v = g.t[it.i]
  if v == 0 then
    c.fill(it.x, it.y, it.w, it.h, "light", px(10))
    return
  end
  local home = v == it.i
  if home then c.fill(it.x, it.y, it.w, it.h, "black", px(10))
  else c.rect(it.x, it.y, it.w, it.h, {width = px(3), radius = px(10)}) end
  local font = it.w >= px(110) and "digits_large" or "digits"
  c.text(it.x, it.y + (it.h - K.lh[font]) // 2, tostring(v), {font = font, w = it.w, align = "center", ink = home and "white" or "black"})
end

local function paint_status(it)
  local text = "步数 " .. g.moves .. "    归位 " .. S.placed(g) .. " / " .. (g.n * g.n - 1)
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, text, {font = "title", w = it.w, align = "center"})
end

local function solved()
  g.done = true
  local r = st.rec[g.n] or {moves = g.moves, ms = g.ms, wins = 0}
  local better = r.wins == 0 or g.moves < r.moves or g.ms < r.ms
  r.moves, r.ms, r.wins = math.min(r.moves, g.moves), math.min(r.ms, g.ms), r.wins + 1
  st.rec[g.n] = r
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "还原成功", cancel = leave,
           text = g.n .. "×" .. g.n .. "：" .. g.moves .. " 步，用时 " .. K.clock(g.ms // 1000) .. (better and "。新记录！" or "。"),
           buttons = {{text = "返回", on = leave}, {text = "再来一局", primary = true, on = function() new_game() end}}}
end

local function moved(changed)
  if not changed then return end
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 60000)
  last = now
  local list = {status}
  for _, i in ipairs(changed) do list[#list + 1] = cells[i] end
  K.repaint(list)
  if S.solved(g) then solved() else save() end
end

Game.title = "数字推盘"
Game.draw = function()
  local x0, y0, cell, gap = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(8), paint = paint_status}
  for i = 1, g.n * g.n do
    local r, col = (i - 1) // g.n, (i - 1) % g.n
    cells[i] = K.add{id = "tile", idx = i, i = i, x = x0 + col * (cell + gap), y = y0 + r * (cell + gap), w = cell, h = cell,
                     paint = paint_tile, on = function(it) moved(S.push(g, it.i)) end}
  end
  K.button{id = "restart", x = K.cx, y = K.bottom - K.btn_h, w = K.cw, text = "重开一盘", on = function()
    K.dialog{title = "重开一盘？", text = "这一盘的进度会清除。", buttons = {
      {text = "取消"}, {text = "重开", primary = true, on = function() new_game() end}}}
  end}
end
Game.swipe = function(_, e)
  moved(S.slide(g, e.dir))
  return true
end
Game.key = function(_, e)
  local dir = e.key == "up" and (e.long and "left" or "up") or (e.long and "right" or "down")
  moved(S.slide(g, dir))
  return true
end

-- Home card: the puzzle in progress (or one nearly solved) and the records of the chosen size.
local function home_card(x, y, w, h)
  local live = g and not g.done
  local n = live and g.n or st.size
  local t = live and g.t
  if not t then
    t = {}
    for i = 1, n * n - 1 do t[i] = i end
    t[n * n] = 0
    t[n * n - 1], t[n * n] = 0, n * n - 1
  end
  local r = st.rec[n]
  K.card(x, y, w, h, function(bx, by, bw, bh)
    K.mini_grid(bx, by, bw, bh, n, n, function(i, cx, cy, s)
      local v = t[i]
      local rr = math.max(2, s // 8)
      if v == 0 then return c.fill(cx, cy, s, s, "light", rr) end
      local home = v == i
      if home then c.fill(cx, cy, s, s, "black", rr) else c.rect(cx, cy, s, s, {width = math.max(1, s // 20), radius = rr}) end
      local txt = tostring(v)
      local font = K.num_font(s - 4, s - 6, {txt})
      if font == "body" and (K.lh.body > s or c.measure(txt, "body") > s - 4) then font = "small" end
      c.text(cx, cy + (s - K.lh[font]) // 2, txt, {font = font, w = s, align = "center", ink = home and "white" or "black"})
    end, math.max(2, px(5)))
  end, {{r and tostring(r.moves) or "-", n .. "×" .. n .. " 最短步数"}, {r and K.clock(r.ms // 1000) or "--:--", "最快"},
        {tostring(r and r.wins or 0), "完成局数"}})
end

Home.title = "数字推盘"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local labels, sel = {}, 1
  for i, n in ipairs(SIZES) do
    labels[i] = n .. "×" .. n
    if n == st.size then sel = i end
  end
  K.menu{
    cont = g and not g.done and ("继续  " .. g.n .. "×" .. g.n .. " · 第 " .. g.moves .. " 步"),
    on_cont = function() last = bobo.time.ms(); K.go(Game) end,
    on_new = function() new_game(); K.go(Game) end,
    card = home_card,
    settings = {{label = "盘面大小", labels = labels, sel = sel, id = "size",
                 pick = function(i) st.size = SIZES[i]; save(); K.render() end}},
    rows = {{id = "records", text = "记录", on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    g = K.load("g")
    last = bobo.time.ms()
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
