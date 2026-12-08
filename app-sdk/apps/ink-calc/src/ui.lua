-- ink-calc: 计算器 (engine: apps/calculator/engine.lua — shunting-yard, no load()). Pages: calculator (live result,
-- 24-key pad) -> history (tap = take the result back, long press = delete, clear all).
local K, E = kit, engine
local c, px = K.c, K.px

local st = {calc = E.new_state(), hist = {}}
-- Two engine messages use characters the built-in font lacks.
E.ERR.operand, E.ERR.sqrt = "这里要一个运算符", "小于 0 的数不能开方"
local Calc, History = {}, {}
local display

-- {label, engine key, span}
local PAD = {
  {"C", "C"}, {"退格", "⌫"}, {"(", "("}, {")", ")"}, {"÷", "÷"},  -- glyphs-ok: second field is the engine key, the label is drawn
  {"7", "7"}, {"8", "8"}, {"9", "9"}, {"×", "×"}, {"开方", "√"},  -- glyphs-ok: second field is the engine key, the label is drawn
  {"4", "4"}, {"5", "5"}, {"6", "6"}, {"-", "-"}, {"^", "^"},
  {"1", "1"}, {"2", "2"}, {"3", "3"}, {"+", "+"}, {"%", "%"},
  {"±", "±"}, {"0", "0"}, {".", "."}, {"=", "=", 2},
}

local function save() K.save("st", st) end

local function paint_display(it)
  local s = st.calc
  -- The built-in font has no √: the expression shows 开方 in its place.
  local lines = s.expr == "" and {} or K.wrap((s.expr:gsub("√", "开方")), it.w, "title")  -- glyphs-ok: √ is replaced before drawing
  local y = it.y + px(8)
  local fit = math.max(1, (it.h - K.lh.digits_large - px(24)) // (K.lh.title + px(4)))
  for k = math.max(1, #lines - fit + 1), #lines do
    c.text(it.x, y, lines[k], {font = "title", w = it.w, align = "right"})
    y = y + K.lh.title + px(4)
  end
  local out = s.err or (s.done and "" or E.preview(s)) or ""
  if s.done then out = "= " .. s.shown end
  if s.expr == "" and out == "" then out = "0" end
  local font = (not s.err and not c.missing(out, "digits_large") and c.measure(out, "digits_large") <= it.w) and "digits_large" or "title"
  c.text(it.x, it.y + it.h - K.lh[font] - px(6), out, {font = font, bold = font == "title", w = it.w, align = "right"})
  c.line(it.x, it.y + it.h - 1, it.x + it.w, it.y + it.h - 1, {width = 1, ink = "dark"})
end

local function press(key)
  local s = st.calc
  local was = s.done
  E.press(s, key)
  if key == "=" and s.done and not was then
    table.insert(st.hist, 1, {(s.history[1].expr:gsub("√", "开方")), s.history[1].result})  -- glyphs-ok: √ is replaced before drawing
    if #st.hist > 30 then st.hist[31] = nil end
  end
  save()
  K.repaint({display})
end

Calc.title = "计算器"
Calc.tools = {{text = "历史", on = function() K.go(History) end}}
Calc.draw = function()
  local cols, rows = 5, 5
  local gap = px(8)
  local kh = math.min(px(100), (K.bottom - K.top - px(150) - gap * (rows - 1)) // rows)
  local ky = K.bottom - rows * kh - (rows - 1) * gap
  display = K.add{x = K.cx, y = K.top, w = K.cw, h = ky - K.top - px(14), paint = paint_display}
  local kw = (K.cw - gap * (cols - 1)) // cols
  local col, row = 0, 0
  for i, k in ipairs(PAD) do
    local span = k[3] or 1
    K.button{id = "key", idx = i, x = K.cx + col * (kw + gap), y = ky + row * (kh + gap), w = kw * span + gap * (span - 1),
             h = kh, text = k[1], font = #k[1] > 2 and "body" or "title", primary = k[2] == "=",
             on = function() press(k[2]) end}
    col = col + span
    if col >= cols then col, row = 0, row + 1 end
  end
end

History.title = "历史"
History.tools = {{text = "清空", on = function()
  K.dialog{title = "清空历史？", text = "共 " .. #st.hist .. " 条，清空后不能恢复。",
           buttons = {{text = "取消"}, {text = "清空", primary = true, on = function() st.hist = {}; save() end}}}
end}}
History.draw = function(p)
  local rows = {}
  for i, h in ipairs(st.hist) do
    rows[i] = {id = "hist", idx = i, text = h[1], detail = "= " .. h[2],
               on = function()
                 -- Take the result back as the start of a new expression.
                 st.calc.expr, st.calc.shown, st.calc.done, st.calc.err = h[2], nil, false, nil
                 save()
                 K.back()
               end,
               hold = function()
                 table.remove(st.hist, i)
                 save()
                 K.render()
               end}
  end
  K.list(p, rows, K.top, K.bottom - K.lh.small - px(16), "还没有算过")
  if #rows > 0 then
    c.text(K.cx, K.bottom - K.lh.small, "点一条取回结果，长按删除", {font = "small", ink = "dark", w = K.cw, align = "center"})
  end
end

return {
  start = function()
    st = K.load("st") or st
    K.open(st.page == "history" and {Calc, History} or {Calc})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == History and "history" or nil
    save()
  end,
}
