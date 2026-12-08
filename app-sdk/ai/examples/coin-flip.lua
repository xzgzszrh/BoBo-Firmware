-- 正反面（抛硬币）：点「翻一次」先画硬币立起来的样子，0.4 秒后揭晓正反面（墨水屏不做逐帧动画）。
-- 记录正反次数和最近 30 次；连翻 10 次直接出汇总。退出后回到原来的页面和数据。
local K = kit
local c, px = K.c, K.px

local MAX_HISTORY = 30
local st = {heads = 0, tails = 0, history = {}, last = nil, page = nil}
local Main, Records = {title = "正反面"}, {title = "记录"}
local coin                -- the coin control: repainted on its own when it flips
local flipping = false

local function save() K.save("st", st) end

local function clock_text(t)
  if not t then return "" end
  local l = t + bobo.time.tz()
  return string.format("%d:%02d", l // 3600 % 24, l // 60 % 60)
end

local function record(side)
  if side == "h" then st.heads = st.heads + 1 else st.tails = st.tails + 1 end
  table.insert(st.history, 1, {side = side, n = st.heads + st.tails, t = bobo.time.now()})
  if #st.history > MAX_HISTORY then st.history[MAX_HISTORY + 1] = nil end
  st.last = side
end

-- Coin faces ------------------------------------------------------------------------------------------------
local function disc(cx, cy, d, ink) c.fill(cx - d // 2, cy - d // 2, d, d, ink, d // 2) end

local function paint_coin(it)
  local d = math.min(it.w - px(40), it.h - px(32) - K.lh.title)  -- the coin fills the control (Main.draw sizes it)
  local cx, cy = it.x + it.w // 2, it.y + px(10) + d // 2
  if flipping then
    -- On its edge: a narrow upright band with a line where the faces meet.
    local w = d // 6
    c.fill(cx - w // 2, cy - d // 2, w, d, "black", w // 2)
    c.line(cx, cy - d // 2 + px(10), cx, cy + d // 2 - px(10), {width = px(2), ink = "white"})
  elseif st.last then
    disc(cx, cy, d, "black")
    disc(cx, cy, d - px(12), "white")
    c.rect(cx - (d - px(36)) // 2, cy - (d - px(36)) // 2, d - px(36), d - px(36), {width = px(3), radius = (d - px(36)) // 2})
    if st.last == "h" then
      -- Heads: a six-ray star.
      local r = d // 4
      for k = 0, 5 do
        local a = k * math.pi / 3
        c.line(cx, cy, cx + math.floor(r * math.cos(a)), cy + math.floor(r * math.sin(a)), {width = px(6)})
      end
      disc(cx, cy, d // 6, "black")
    else
      -- Tails: the value.
      c.text(cx - d // 2, cy - K.lh.digits_large // 2, "1", {font = "digits_large", w = d, align = "center"})
    end
  else
    disc(cx, cy, d, "light")
    disc(cx, cy, d - px(12), "white")
    c.rect(cx - (d - px(36)) // 2, cy - (d - px(36)) // 2, d - px(36), d - px(36), {width = px(3), radius = (d - px(36)) // 2, ink = "dark"})
  end
  local label = flipping and "翻转中…" or (st.last == "h" and "正面" or st.last == "t" and "反面" or "点「翻一次」开始")
  K.label(it.x, cy + d // 2 + px(14), it.w, K.lh.title + px(8), label, "title", true)
end

-- Actions ---------------------------------------------------------------------------------------------------
local flip
flip = function()
  if flipping then return end
  flipping = true
  K.repaint({coin})
  K.after(400, function()
    flipping = false
    record(math.random(2) == 1 and "h" or "t")
    save()
    K.render()
  end)
end

local function flip_many(n)
  if flipping then return end
  local h = 0
  for _ = 1, n do
    local side = math.random(2) == 1 and "h" or "t"
    if side == "h" then h = h + 1 end
    record(side)
  end
  save()
  K.render()
  K.toast(("%d 次：正面 %d · 反面 %d"):format(n, h, n - h))
end

-- Pages -----------------------------------------------------------------------------------------------------
Main.tools = {{text = "记录", on = function() K.go(Records) end}}
Main.draw = function()
  -- Layout: the coin takes its size from the height left between the title bar and the buttons, and the coin plus
  -- the counts line are centred in it, so neither screen has a large empty band.
  local stats_h = px(24) + K.lh.body
  local free = K.bottom - K.btn_h - px(16) - K.top
  local d = math.min(K.cw - px(40), px(340), free - stats_h - px(32) - K.lh.title - px(40))
  local h = d + px(32) + K.lh.title
  local y = K.top + (free - h - stats_h) // 2
  coin = K.add{id = "coin", x = K.cx, y = y, w = K.cw, h = h, paint = paint_coin, on = flip}
  y = y + coin.h + px(24)
  local total = st.heads + st.tails
  local line = total > 0 and ("正面 %d · 反面 %d · 共 %d 次"):format(st.heads, st.tails, total) or "还没有翻过"
  c.text(K.cx, y, line, {font = "body", ink = "dark", w = K.cw, align = "center"})
  K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
    {id = "ten", text = "连翻 10 次", on = function() flip_many(10) end},
    {id = "flip", text = "翻一次", primary = true, on = flip},
  })
end

local function clear()
  K.dialog{title = "清空记录", text = "正反次数和最近的记录都会清空。", buttons = {
    {text = "取消"},
    {text = "清空", primary = true, on = function()
      st.heads, st.tails, st.history, st.last = 0, 0, {}, nil
      save()
    end},
  }}
end

Records.tools = {{text = "清空", on = clear}}
Records.draw = function(p)
  local y = K.top
  local total = st.heads + st.tails
  local half = (K.cw - K.gap) // 2
  for i, side in ipairs({{"正面", st.heads}, {"反面", st.tails}}) do
    local x = K.cx + (i - 1) * (half + K.gap)
    c.rect(x, y, half, K.lh.digits + K.lh.body + px(30), {width = px(2), radius = K.r})
    c.text(x, y + px(10), side[1], {font = "body", ink = "dark", w = half, align = "center"})
    c.text(x, y + px(14) + K.lh.body, tostring(side[2]), {font = "digits", w = half, align = "center"})
  end
  y = y + K.lh.digits + K.lh.body + px(30) + px(16)
  -- Proportion bar.
  c.rect(K.cx, y, K.cw, px(16), {width = px(2), radius = px(8)})
  if total > 0 and st.heads > 0 then c.fill(K.cx, y, math.max(px(16), K.cw * st.heads // total), px(16), "black", px(8)) end
  y = y + px(16) + px(8)
  c.text(K.cx, y, total > 0 and ("正面占 %d%%"):format(st.heads * 100 // total) or "", {font = "small", ink = "dark"})
  y = y + K.lh.small + px(16)
  local rows = {}
  for i, h in ipairs(st.history) do
    rows[i] = {id = "h", idx = i, text = ("第 %d 次 · %s"):format(h.n, h.side == "h" and "正面" or "反面"),
               detail = clock_text(h.t), on = function() end}
  end
  K.list(p, rows, y, K.bottom, "翻过的结果会记在这里")
end

return {
  start = function()
    local saved = K.load("st")
    if type(saved) == "table" then
      st = saved
      st.heads, st.tails, st.history = st.heads or 0, st.tails or 0, st.history or {}
    end
    K.open(st.page == "records" and {Main, Records} or {Main})
  end,
  event = function(e) K.event(e) end,
  stop = function()
    st.page = K.page() == Records and "records" or nil
    save()
  end,
}
