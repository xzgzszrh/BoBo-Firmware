-- 计数器：最小的完整轻应用（system.md §8 的骨架）。大数字、加一 / 减一、清零确认、退出后保留。
-- 版式（system.md §4）：主体是一个按剩余空间取大小、上下居中的圆盘，按钮贴底，首屏不留大片空白；
-- 点圆盘也能加一；计数变了只重画圆盘（K.repaint），不整屏刷新。
local K = kit
local c, px = K.c, K.px

local st = {count = 0, best = 0}
local Main = {title = "计数器"}
local dial                                -- 圆盘控件

local function save() K.save("st", st) end

local function add(n)
  st.count = math.max(0, st.count + n)
  if st.count > st.best then st.best = st.count end
  save()
  K.repaint({dial})
end

local function paint_dial(it, focused)
  local d = math.min(it.w, it.h)
  local x, y = it.x + (it.w - d) // 2, it.y + (it.h - d) // 2
  local cx, cy, r = x + d // 2, y + d // 2, d // 2
  c.rect(x, y, d, d, {width = px(4), radius = r})
  -- 12 ticks inside the rim; the first (count % 12) are bold, so every tap visibly changes the dial.
  local lit = st.count % 12
  for k = 0, 11 do
    local a = k * math.pi / 6 - math.pi / 2
    local r0, r1 = r - px(14), r - px(k < lit and 34 or 26)
    c.line(cx + math.floor(r0 * math.cos(a)), cy + math.floor(r0 * math.sin(a)),
           cx + math.floor(r1 * math.cos(a)), cy + math.floor(r1 * math.sin(a)), {width = px(k < lit and 6 or 2)})
  end
  local ty = cy - (K.lh.digits_large + K.lh.body) // 2
  c.text(x, ty, tostring(st.count), {font = "digits_large", w = d, align = "center"})
  c.text(x, ty + K.lh.digits_large, st.best > 0 and ("最多 %d"):format(st.best) or "次",
         {font = "body", ink = "dark", w = d, align = "center"})
  if focused then   -- a round focus ring for a round control
    c.rect(x + px(6), y + px(6), d - px(12), d - px(12), {width = px(3), radius = r - px(6)})
  end
end

Main.tools = {{text = "清零", on = function()
  K.dialog{title = "清零", text = "计数会回到 0。", buttons = {
    {text = "取消"},
    {text = "清零", primary = true, on = function() st.count = 0 save() end},
  }}
end}}

Main.draw = function()
  local hint_h = K.lh.small + px(20)                    -- 圆盘下面一行说明
  local free = K.bottom - K.btn_h - hint_h - K.top      -- 标题栏和按钮之间剩下的高度
  local d = math.min(K.cw * 3 // 4, free - px(40))      -- 圆盘按剩余空间取大小（不超过内容宽的 3/4）
  dial = K.add{id = "dial", x = K.cx, y = K.top + (free - d) // 2, w = K.cw, h = d, paint = paint_dial,
               on = function() add(1) end}
  c.text(K.cx, K.bottom - K.btn_h - hint_h, "点表盘或「加一」计数", {font = "small", ink = "dark", w = K.cw, align = "center"})
  K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
    {id = "minus", text = "减一", on = function() add(-1) end},
    {id = "plus", text = "加一", primary = true, on = function() add(1) end},
  })
end

return {
  start = function()
    local saved = K.load("st")
    if type(saved) == "table" then
      st.count, st.best = tonumber(saved.count) or 0, tonumber(saved.best) or 0
    end
    K.open({Main})
  end,
  event = function(e) K.event(e) end,
  stop = function() save() end,
}
