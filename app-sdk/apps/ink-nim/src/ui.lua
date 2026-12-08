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
