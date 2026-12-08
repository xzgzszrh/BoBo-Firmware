-- ==== 模块 engine ====
local engine = (function()
-- calculator/engine.lua -- expression calculator, keypad model (S5 M1).
-- Single-file module: no require, no globals, no io/os/load: expressions are
-- tokenized and evaluated with the shunting-yard algorithm, never compiled.
--
-- Grammar: numbers (12, 3.5, .5), + - × ÷ (also * /), ^ (right-assoc),
-- unary minus/plus, prefix √, postfix % (x% = x / 100), parentheses.
-- Precedence: + - < × ÷ < unary - and √ < ^ < %   (so -2^2 = -4, 2^-1 = 0.5).
-- All arithmetic is in doubles (no silent int64 wrap-around); results are
-- shown with up to 12 significant digits, so 0.1 + 0.2 shows 0.3.

local M = {}

M.MAX_LEN = 80 -- bytes of input

local BIN = {
  ["+"] = {1, "L"}, ["-"] = {1, "L"}, ["*"] = {2, "L"}, ["/"] = {2, "L"}, ["^"] = {4, "R"},
}
local PREFIX_PREC = 3

local ERR = {
  empty = "请输入算式",
  syntax = "算式不完整",
  number = "数字格式不对",
  paren = "括号不匹配",
  operand = "缺少运算符",
  div0 = "不能除以 0",
  sqrt = "负数不能开方",  -- glyphs-ok: ink-calc replaces this message (E.ERR.sqrt)
  range = "超出范围",
  long = "算式太长",
}
M.ERR = ERR

-- Tokens: {k = "num", v}, {k = "bin", v}, {k = "pre", v = "neg"|"sqrt"},
-- {k = "pct"}, {k = "lp"}, {k = "rp"}.
function M.tokenize(s)
  if #s > M.MAX_LEN then return nil, ERR.long end
  s = s:gsub("×", "*"):gsub("÷", "/"):gsub("√", "r"):gsub("−", "-")  -- glyphs-ok: internal key, never drawn
  local toks, i, n = {}, 1, #s
  local expect_operand = true
  while i <= n do
    local c = s:sub(i, i)
    if c == " " then
      i = i + 1
    elseif c:match("[%d%.]") then
      local num = s:match("^[%d%.]+", i)
      local _, dots = num:gsub("%.", "")
      if dots > 1 or num == "." then return nil, ERR.number end
      if not expect_operand then return nil, ERR.operand end
      toks[#toks + 1] = {k = "num", v = tonumber(num) + 0.0}
      expect_operand = false
      i = i + #num
    elseif c == "(" then
      if not expect_operand then return nil, ERR.operand end
      toks[#toks + 1] = {k = "lp"}
      i = i + 1
    elseif c == ")" then
      if expect_operand then return nil, ERR.syntax end
      toks[#toks + 1] = {k = "rp"}
      i = i + 1
    elseif c == "%" then
      if expect_operand then return nil, ERR.syntax end
      toks[#toks + 1] = {k = "pct"}
      i = i + 1
    elseif c == "r" then
      if not expect_operand then return nil, ERR.operand end
      toks[#toks + 1] = {k = "pre", v = "sqrt"}
      i = i + 1
    elseif BIN[c] then
      if expect_operand then
        if c == "-" then
          toks[#toks + 1] = {k = "pre", v = "neg"}
        elseif c ~= "+" then
          return nil, ERR.syntax
        end
      else
        toks[#toks + 1] = {k = "bin", v = c}
        expect_operand = true
      end
      i = i + 1
    else
      return nil, ERR.syntax
    end
  end
  if #toks == 0 then return nil, ERR.empty end
  if expect_operand then return nil, ERR.syntax end
  return toks
end

-- Shunting-yard: tokens -> RPN list.
function M.to_rpn(toks)
  local out, ops = {}, {}
  for _, t in ipairs(toks) do
    if t.k == "num" or t.k == "pct" then
      out[#out + 1] = t
    elseif t.k == "pre" or t.k == "lp" then
      ops[#ops + 1] = t
    elseif t.k == "bin" then
      local p, assoc = BIN[t.v][1], BIN[t.v][2]
      while #ops > 0 do
        local top = ops[#ops]
        local tp = (top.k == "bin" and BIN[top.v][1]) or (top.k == "pre" and PREFIX_PREC) or nil
        if not tp or not (tp > p or (tp == p and assoc == "L")) then break end
        out[#out + 1] = top
        ops[#ops] = nil
      end
      ops[#ops + 1] = t
    elseif t.k == "rp" then
      while #ops > 0 and ops[#ops].k ~= "lp" do
        out[#out + 1] = ops[#ops]
        ops[#ops] = nil
      end
      if #ops == 0 then return nil, ERR.paren end
      ops[#ops] = nil
    end
  end
  while #ops > 0 do
    local top = ops[#ops]
    if top.k == "lp" then return nil, ERR.paren end
    out[#out + 1] = top
    ops[#ops] = nil
  end
  return out
end

local function finite(x) return x == x and x ~= math.huge and x ~= -math.huge end

function M.eval_rpn(rpn)
  local st = {}
  for _, t in ipairs(rpn) do
    if t.k == "num" then
      st[#st + 1] = t.v
    elseif t.k == "pct" then
      st[#st] = st[#st] / 100
    elseif t.k == "pre" then
      local a = st[#st]
      if t.v == "neg" then
        st[#st] = -a
      else
        if a < 0 then return nil, ERR.sqrt end
        st[#st] = math.sqrt(a)
      end
    else
      local b = st[#st]
      st[#st] = nil
      local a = st[#st]
      if a == nil or b == nil then return nil, ERR.syntax end
      local r
      if t.v == "+" then
        r = a + b
      elseif t.v == "-" then
        r = a - b
      elseif t.v == "*" then
        r = a * b
      elseif t.v == "/" then
        if b == 0 then return nil, ERR.div0 end
        r = a / b
      else
        if a < 0 and b ~= math.floor(b) then return nil, ERR.sqrt end
        if a == 0 and b < 0 then return nil, ERR.div0 end
        r = a ^ b
      end
      st[#st] = r
    end
    if not finite(st[#st]) then return nil, ERR.range end
  end
  if #st ~= 1 then return nil, ERR.syntax end
  return st[1]
end

-- Evaluates an expression string. Returns a number or nil, message.
function M.evaluate(s)
  local toks, err = M.tokenize(s)
  if not toks then return nil, err end
  local rpn
  rpn, err = M.to_rpn(toks)
  if not rpn then return nil, err end
  return M.eval_rpn(rpn)
end

-- Display text: integers in full up to 15 digits, otherwise 12 significant
-- digits; very large / small values in scientific form.
function M.format(x)
  if not finite(x) then return nil, ERR.range end
  if x == 0 then return "0" end
  local ax = math.abs(x)
  if ax < 1e15 and x == math.floor(x) then
    return string.format("%d", math.tointeger(x))
  end
  if ax >= 1e15 or ax < 1e-9 then
    local s = string.format("%.9e", x)
    local mant, exp = s:match("^(.-)e([%+%-]%d+)$")
    mant = mant:gsub("0+$", ""):gsub("%.$", "")
    return mant .. "e" .. tonumber(exp)
  end
  local s = string.format("%.12g", x)
  if s:find("e") then return s end
  if s:find("%.") then s = s:gsub("0+$", ""):gsub("%.$", "") end
  return s
end

-- ------------------------------------------------------------- keypad ----
-- Keys: "0".."9" "." "+" "-" "×" "÷" "^" "(" ")" "%" "√" "±" "C" "⌫" "=".

function M.new_state()
  return {expr = "", shown = nil, err = nil, done = false, history = {}}
end

local OPKEYS = {["+"] = true, ["-"] = true, ["×"] = true, ["÷"] = true, ["^"] = true, ["%"] = true}

local function drop_last_char(s)
  if s == "" then return s end
  local last = utf8.offset(s, -1)
  return s:sub(1, last - 1)
end

-- The last number in the expression: start byte, end byte (or nil).
local function last_number(s)
  local a, b = s:find("[%d%.]+$")
  return a, b
end

function M.press(st, key)
  st.err = nil
  if key == "C" then
    st.expr, st.shown, st.done = "", nil, false
    return st
  end
  if key == "⌫" then  -- glyphs-ok: internal key, never drawn
    if st.done then
      st.done = false
    else
      st.expr = drop_last_char(st.expr)
    end
    return st
  end
  if key == "=" then
    local v, err = M.evaluate(st.expr)
    if v == nil then
      st.err = err
      return st
    end
    local text = M.format(v)
    table.insert(st.history, 1, {expr = st.expr, result = text})
    if #st.history > 10 then st.history[11] = nil end
    st.expr, st.shown, st.done = text, text, true
    return st
  end
  if key == "±" then
    local a = last_number(st.expr)
    if not a then return st end
    local before = st.expr:sub(a - 1, a - 1)
    local prev = st.expr:sub(1, a - 2)
    local unary = before == "-" and (prev == "" or prev:match("[%+%-×÷%^%(]$"))
    if unary then
      st.expr = prev .. st.expr:sub(a)
    else
      st.expr = st.expr:sub(1, a - 1) .. "-" .. st.expr:sub(a)
    end
    st.done = false
    return st
  end
  if st.done then
    -- after "=": an operator continues from the result, anything else starts over
    if not OPKEYS[key] then st.expr = "" end
    st.done = false
  end
  if #st.expr + #key > M.MAX_LEN then
    st.err = ERR.long
    return st
  end
  st.expr = st.expr .. key
  return st
end

-- Running result while typing (nil when the expression is not complete).
function M.preview(st)
  local v = M.evaluate(st.expr)
  if v == nil then return nil end
  return M.format(v)
end

return M
end)()

-- ==== 界面（K = kit）====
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
