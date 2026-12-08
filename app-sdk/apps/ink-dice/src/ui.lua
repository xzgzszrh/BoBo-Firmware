-- ink-dice: 随机工具 (engine: apps/dice-draw/engine.lua; seedable rng saved between runs).
-- One page with four tabs — dice, coin, number, draw lots — plus a history page. Only the result area and the
-- tab's own controls are refreshed after a roll.
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

local TABS = {"点数", "正反", "随机数", "选一个"}
-- Lists for "选一个" (the engine's own presets use characters the built-in font lacks).
local LISTS = {
  {title = "今天做哪个", options = {"看书", "运动", "写字", "画画", "早睡", "学习"}},
  {title = "做不做", options = {"做", "不做", "再想想"}},
  {title = "哪天", options = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"}},
  {title = "1 到 10", options = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}},
}
local st = {tab = 1, count = 2, sides = 6, lo = 1, hi = 100, list = 1, hist = {}, heads = 0, tails = 0}
local last  -- the latest result of the open tab: {kind=, ...}
local rng
local Main, History = {}, {}
local out

local function save()
  st.rng = rng:save()
  K.save("st", st)
end

local PIPS = {{5}, {1, 9}, {1, 5, 9}, {1, 3, 7, 9}, {1, 3, 5, 7, 9}, {1, 3, 4, 6, 7, 9}}
local function die(x, y, s, v, sides)
  c.rect(x, y, s, s, {width = px(3), radius = s // 6})
  if sides == 6 then
    local d = s // 6
    for _, p in ipairs(PIPS[v]) do
      local col, r = (p - 1) % 3, (p - 1) // 3
      c.fill(x + s // 4 + col * s // 4 - d // 2, y + s // 4 + r * s // 4 - d // 2, d, d, "black", d // 2)
    end
  else
    local font = K.num_font(s - px(8), s - px(12), {tostring(v)})
    c.text(x, y + (s - K.lh[font]) // 2, tostring(v), {font = font, w = s, align = "center"})
  end
end

local function paint_out(it)
  if not last then
    c.text(it.x, it.y + it.h // 2 - K.lh.body, "点下面的黑色按键试试", {font = "body", ink = "dark", w = it.w, align = "center"})
    return
  end
  if last.kind == "dice" then
    -- Dice as big as the area allows (width and height), the block centred with the sum under it.
    local n, gap = #last.rolls, px(14)
    local per = n <= 3 and n or (n <= 8 and 4 or 5)
    local rows = (n + per - 1) // per
    local s = math.min(px(160), (it.w - gap * (per - 1)) // per,
                       (it.h - K.lh.title - px(24) - gap * (rows - 1)) // rows)
    local y = it.y + (it.h - rows * s - (rows - 1) * gap - K.lh.title - px(16)) // 2
    for i, v in ipairs(last.rolls) do
      local r, col = (i - 1) // per, (i - 1) % per
      local inrow = math.min(per, n - r * per)
      local x = it.x + (it.w - (inrow * s + (inrow - 1) * gap)) // 2 + col * (s + gap)
      die(x, y + r * (s + gap), s, v, last.sides)
    end
    local ty = y + rows * (s + gap) - gap + px(16)
    c.text(it.x, ty, "合计 " .. last.sum, {font = "title", bold = true, w = it.w, align = "center"})
  elseif last.kind == "coin" then
    local d = math.min(it.h - K.lh.body - px(30), px(260), it.w)
    local x, y = it.x + (it.w - d) // 2, it.y + (it.h - d - K.lh.body - px(14)) // 2
    local heads = last.side == "heads"
    if heads then c.fill(x, y, d, d, "black", d // 2) else c.rect(x, y, d, d, {width = px(5), radius = d // 2}) end
    c.text(x, y + (d - K.lh.title) // 2, heads and "正面" or "反面", {font = "title", bold = true, w = d, align = "center", ink = heads and "white" or "black"})
    c.text(it.x, y + d + px(14), "正面 " .. st.heads .. " 次 · 反面 " .. st.tails .. " 次", {font = "body", ink = "dark", w = it.w, align = "center"})
  else
    -- A drawn lot: a framed card with the result and, under it, the range or the list it came from.
    local s = tostring(last.value)
    local cw, ch = math.min(it.w, px(340)), math.min(it.h - px(8), px(240))
    local x, y = it.x + (it.w - cw) // 2, it.y + (it.h - ch) // 2
    c.rect(x, y, cw, ch, {width = px(3), radius = K.r * 2})
    c.rect(x + px(8), y + px(8), cw - px(16), ch - px(16), {width = 1, radius = K.r * 2 - px(6), ink = "dark"})
    local nh = last.note and (K.lh.body + px(14)) or 0
    local font = c.missing(s, "digits_large") and "title" or K.num_font(ch - nh - px(40), cw - px(40), {s})
    c.text(x, y + (ch - nh - K.lh[font]) // 2, s, {font = font, bold = font == "title", w = cw, align = "center"})
    if last.note then c.text(x, y + ch - nh - px(10), last.note, {font = "body", ink = "dark", w = cw, align = "center"}) end
  end
end

local function record(text)
  E.remember(st.hist, text)
  save()
  K.repaint({out})
end

local function go()
  local t = st.tab
  if t == 1 then
    local r = E.roll(rng, st.count, st.sides)
    last = {kind = "dice", rolls = r.rolls, sum = r.sum, sides = st.sides}
    record(st.count .. "个" .. st.sides .. "面：" .. table.concat(r.rolls, "+") .. " = " .. r.sum)
  elseif t == 2 then
    local side = E.coin(rng)
    if side == "heads" then st.heads = st.heads + 1 else st.tails = st.tails + 1 end
    last = {kind = "coin", side = side}
    record(side == "heads" and "正反：正面" or "正反：反面")
  elseif t == 3 then
    local v = E.number(rng, st.lo, st.hi)
    last = {kind = "number", value = v, note = math.min(st.lo, st.hi) .. " 到 " .. math.max(st.lo, st.hi)}
    record("随机数 " .. last.note .. "：" .. v)
  else
    local l = LISTS[st.list]
    local v = E.draw(rng, l.options, 1)[1]
    last = {kind = "draw", value = v, note = l.title}
    record("选一个 " .. l.title .. "：" .. v)
  end
end

local function ask_number(which)
  K.ask(which == "lo" and "最小值" or "最大值", tostring(st[which]), 10, function(ok, v)
    local n = ok and math.tointeger(tonumber(v))
    if n then st[which] = n; save() end
  end)
end

Main.title = "随机工具"
Main.tools = {{text = "历史", on = function() K.go(History) end}}
Main.draw = function()
  local y = K.top
  K.seg(K.cx, y, K.cw, K.btn_h, TABS, st.tab, function(i) st.tab, last = i, nil; save(); K.render() end, nil, "tab")
  y = y + K.btn_h + px(20)
  local t = st.tab
  if t == 1 then
    y = K.stepper(y, "个数", tostring(st.count),
      function() if st.count > 1 then st.count = st.count - 1; save(); K.render() end end,
      function() if st.count < E.MAX_DICE then st.count = st.count + 1; save(); K.render() end end)
    local labels, sel = {}, 1
    for i, s in ipairs(E.SIDES) do
      if s > 2 then labels[#labels + 1] = tostring(s) end
      if s == st.sides then sel = i - 1 end
    end
    c.text(K.cx, y, "面数", {font = "body", ink = "dark"})
    y = y + K.lh.body + px(8)
    K.seg(K.cx, y, K.cw, K.btn_h, labels, sel, function(i) st.sides = E.SIDES[i + 1]; save(); K.render() end, "body", "sides")
    y = y + K.btn_h + px(16)
  elseif t == 3 then
    K.row{id = "lo", y = y, text = "最小", detail = tostring(st.lo), chevron = true, on = function() ask_number("lo") end}
    K.row{id = "hi", y = y + K.row_h, text = "最大", detail = tostring(st.hi), chevron = true, on = function() ask_number("hi") end}
    y = y + 2 * K.row_h + px(16)
  elseif t == 4 then
    local l = LISTS[st.list]
    K.row{id = "list", y = y, text = "清单：" .. l.title, sub = table.concat(l.options, " · "), chevron = true,
          on = function() st.list = st.list % #LISTS + 1; last = nil; save(); K.render() end}
    y = y + K.row_h + px(16)
  end
  local by = K.bottom - K.btn_h - px(10)
  out = K.add{x = K.cx, y = y, w = K.cw, h = by - y - px(16), paint = paint_out, on = go}
  K.button{id = "go", x = K.cx, y = by, w = K.cw, h = K.btn_h + px(10), primary = true, font = "title",
           text = ({"摇一次", "翻一次", "选一个数", "选一个"})[t], on = go}
end

History.title = "历史"
History.tools = {{text = "清空", on = function()
  K.dialog{title = "清空历史？", text = "共 " .. #st.hist .. " 条。", buttons = {{text = "取消"},
           {text = "清空", primary = true, on = function() st.hist, st.heads, st.tails = {}, 0, 0; save() end}}}
end}}
History.draw = function(p)
  local rows = {}
  for i, h in ipairs(st.hist) do rows[i] = {id = "hist", idx = i, text = h, on = function() end} end
  K.list(p, rows, K.top, K.bottom, "还没有结果")
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    K.open(st.page == "history" and {Main, History} or {Main})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == History and "history" or nil
    save()
  end,
}
