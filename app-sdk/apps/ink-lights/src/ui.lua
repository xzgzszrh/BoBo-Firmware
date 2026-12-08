-- ink-lights: 关灯. Pages: home (continue / new / board size / records / help) -> game -> win dialog.
local K, L, R = kit, lights, rng_mod
local c, px = K.c, K.px

local SIZES = {3, 4, 5, 6}
local st = {size = 5, rec = {}}   -- rec[n] = {best=, wins=}
local g, rng, hint, last

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then K.save("g", g) else bobo.state.delete("g") end
end

local Game, Home = {}, {}

local function new_game()
  g = L.new(st.size, rng)
  hint, last = nil, bobo.time.ms()
  g.ms = 0
  save()
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for _, n in ipairs(SIZES) do
      local r = st.rec[n]
      rows[#rows + 1] = {text = n .. "×" .. n, sub = r and ("完成 " .. r.wins .. " 局") or "还没有完成",
                         detail = r and ("最短 " .. r.best .. " 步") or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

local function help()
  return K.help("规则", {
    "点一个灯，它和上下左右的灯都会切换开关。目标是把所有灯都关掉。",
    "每一盘都由随机按灯得到，一定有解。“提示”会标出一个该按的灯（计入提示次数）；“撤销”退回上一步。",
    "盘面越大步数越多：3×3 适合入门，5×5 是经典版。退出后再进来会回到这一盘。",
    K.KEYS,
  })
end

-- Board geometry for the current game.
local function geo()
  local n = g.n
  local top = K.top + K.lh.title + px(20)
  local bottom = K.bottom - K.btn_h - px(20)
  local side = math.min(K.cw, bottom - top)
  local gap = px(n >= 6 and 6 or 10)
  local cell = (side - gap * (n - 1)) // n
  side = cell * n + gap * (n - 1)
  return K.x0 + (K.w - side) // 2, top + (bottom - top - side) // 2, cell, gap
end

local cells = {}
local function paint_cell(it, f)
  local on = g.on[it.i] == 1
  local r = px(10)
  if on then
    c.fill(it.x, it.y, it.w, it.h, "black", r)
  else
    c.rect(it.x, it.y, it.w, it.h, {width = px(2), radius = r})
    c.fill(it.x + it.w // 2 - px(4), it.y + it.h // 2 - px(4), px(8), px(8), "dark", px(4))
  end
  if hint == it.i then
    local d = it.w // 3
    c.fill(it.x + (it.w - d) // 2, it.y + (it.h - d) // 2, d, d, on and "white" or "black", d // 2)
  end
  if f then K.ring(it.x, it.y, it.w, it.h, on) end
end

local status
local function status_text()
  return "亮灯 " .. L.lit(g) .. "   步数 " .. g.moves .. (g.hints > 0 and ("   提示 " .. g.hints) or "")
end
local function paint_status(it)
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, status_text(), {font = "title", w = it.w, align = "center"})
end

local function won()
  g.done = true
  local r = st.rec[g.n] or {best = g.moves, wins = 0}
  local first = r.wins == 0 or g.moves < r.best
  r.best = math.min(r.best, g.moves)
  r.wins = r.wins + 1
  st.rec[g.n] = r
  local text = "用了 " .. g.moves .. " 步，" .. K.clock(g.ms // 1000) .. (first and "，新记录！" or "。")
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "灯全关了", text = text, cancel = leave, buttons = {
    {text = "返回", on = leave},
    {text = "再来一局", primary = true, on = function() new_game() end},
  }}
end

local function press(i)
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 60000)
  last = now
  local changed = L.play(g, i)
  local list = {status}
  if hint then
    list[#list + 1] = cells[hint]
    hint = nil
  end
  for _, j in ipairs(changed) do list[#list + 1] = cells[j] end
  K.repaint(list)
  if L.lit(g) == 0 then won() else save() end
end

Game.title = "关灯"
Game.draw = function()
  local x0, y0, cell, gap = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(8), paint = paint_status}
  for i = 1, g.n * g.n do
    local r, col = (i - 1) // g.n, (i - 1) % g.n
    cells[i] = K.add{x = x0 + col * (cell + gap), y = y0 + r * (cell + gap), w = cell, h = cell, i = i, id = "cell", idx = i,
                     paint = paint_cell, on = function(it) press(it.i) end}
  end
  K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
    {text = "提示", id = "hint", on = function()
      local sol = L.solve(g)
      local old = hint and cells[hint]
      hint = sol[1]
      g.hints = g.hints + 1
      local list = {cells[hint], status}
      if old then list[#list + 1] = old end
      if K.keymode() then
        -- Key users land on the hinted lamp: a long press on down switches it.
        list[#list + 1] = K.focused()
        K.set_focus(cells[hint].n)
      end
      K.repaint(list)
    end},
    {text = "撤销", id = "undo", on = function()
      local changed = L.take_back(g)
      if changed then
        local list = {status}
        for _, j in ipairs(changed) do list[#list + 1] = cells[j] end
        K.repaint(list)
        save()
      end
    end},
    {text = "重开", id = "restart", on = function()
      K.dialog{title = "重开一盘？", text = "当前进度会清除。", buttons = {
        {text = "取消"}, {text = "重开", primary = true, on = function() new_game() end}}}
    end},
  })
end

-- Home card: the board in progress (or a sample pattern) and the records of the chosen size.
local function home_card(x, y, w, h)
  local live = g and not g.done
  local n = live and g.n or st.size
  local r = st.rec[n]
  local total = 0
  for _, v in pairs(st.rec) do total = total + v.wins end
  K.card(x, y, w, h, function(bx, by, bw, bh)
    K.mini_grid(bx, by, bw, bh, n, n, function(i, cx, cy, s)
      local row, col = (i - 1) // n, (i - 1) % n
      local on
      if live then on = g.on[i] == 1 else on = (row + col) % 3 == 0 or (row == col) end
      local rr = math.max(2, s // 6)
      if on then c.fill(cx, cy, s, s, "black", rr)
      else
        c.rect(cx, cy, s, s, {width = math.max(1, s // 24), radius = rr})
        local d = math.max(2, s // 7)
        c.fill(cx + (s - d) // 2, cy + (s - d) // 2, d, d, "dark", d // 2)
      end
    end, math.max(2, px(n >= 6 and 4 or 6)))
  end, {{r and tostring(r.best) or "-", n .. "×" .. n .. " 最短步数"}, {tostring(r and r.wins or 0), "完成局数"},
        {tostring(total), "全部大小"}})
end

Home.title = "关灯"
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
