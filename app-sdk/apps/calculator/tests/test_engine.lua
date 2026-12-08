-- Tests for calculator/engine.lua (host only).
local T = ...
local E = T.load("apps/calculator/engine.lua")
local APP = "calculator"

local function val(s)
  local v, err = E.evaluate(s)
  if v == nil then error("evaluate(" .. s .. "): " .. tostring(err), 2) end
  return v
end

local function shows(s) return E.format(val(s)) end

T.test("static check (no load / io / os)", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("precedence and associativity", function()
  T.eq(val("1+2×3"), 7)
  T.eq(val("(1+2)×3"), 9)
  T.eq(val("8-3-2"), 3)
  T.eq(val("8÷4÷2"), 1)
  T.eq(val("2^3^2"), 512)
  T.eq(val("2*3+4/2"), 8)
  T.eq(val("((2))"), 2)
end)

T.test("unary minus, plus, sqrt, percent", function()
  T.eq(val("-2^2"), -4)
  T.eq(val("(-2)^2"), 4)
  T.eq(val("2^-1"), 0.5)
  T.eq(val("5×-3"), -15)
  T.eq(val("5--3"), 8)
  T.eq(val("+4"), 4)
  T.eq(val("√16+9"), 13)
  T.eq(val("√(16+9)"), 5)
  T.eq(val("-√4"), -2)
  T.eq(val("50%"), 0.5)
  T.eq(val("200×10%"), 20)
  T.eq(val("(1+1)%"), 0.02)
end)

T.test("errors are reported, not thrown", function()
  local cases = {
    {"", E.ERR.empty}, {"1+", E.ERR.syntax}, {"1+*2", E.ERR.syntax}, {"(1+2", E.ERR.paren},
    {"1+2)", E.ERR.paren}, {"1/0", E.ERR.div0}, {"1÷(2-2)", E.ERR.div0}, {"√-4", E.ERR.sqrt},
    {"1.2.3", E.ERR.number}, {"2(3)", E.ERR.operand}, {"(1)(2)", E.ERR.operand}, {"2√4", E.ERR.operand},
    {"10^400", E.ERR.range}, {"(-8)^0.5", E.ERR.sqrt}, {"0^-1", E.ERR.div0}, {"abc", E.ERR.syntax},
    {string.rep("1+", 50) .. "1", E.ERR.long}, {".", E.ERR.number},
  }
  for _, c in ipairs(cases) do
    local v, err = E.evaluate(c[1])
    T.eq(v, nil, c[1])
    T.eq(err, c[2], c[1])
  end
end)

T.test("display formatting", function()
  T.eq(shows("0.1+0.2"), "0.3")
  T.eq(shows("1/3"), "0.333333333333")
  T.eq(shows("2/3"), "0.666666666667")
  T.eq(shows("10/4"), "2.5")
  T.eq(shows("999999999999999"), "999999999999999")
  T.eq(shows("99999999×99999999"), "9.9999998e15")
  T.eq(shows("1/3000000000000"), "3.333333333e-13")
  T.eq(shows("0-0"), "0")
  T.eq(shows("-0"), "0")
  T.eq(shows("3-5"), "-2")
  T.eq(E.format(0 / 0), nil)
end)

T.test("no integer wrap-around", function()
  T.eq(shows("9999999999×9999999999"), "9.999999998e19")
  T.ok(val("9223372036854775807+1") > 0)
end)

T.test("keypad: typing, =, continue from the result, start over", function()
  local st = E.new_state()
  for _, k in ipairs({"1", "2", "+", "3", "×", "2"}) do E.press(st, k) end
  T.eq(st.expr, "12+3×2")
  T.eq(E.preview(st), "18")
  E.press(st, "=")
  T.eq(st.shown, "18")
  T.eq(st.history[1].expr, "12+3×2")
  E.press(st, "÷")
  E.press(st, "4")
  E.press(st, "=")
  T.eq(st.shown, "4.5")
  E.press(st, "7") -- a digit after "=" starts over
  T.eq(st.expr, "7")
  E.press(st, "⌫")
  T.eq(st.expr, "")
  E.press(st, "√")
  E.press(st, "9")
  E.press(st, "⌫")
  E.press(st, "⌫")
  T.eq(st.expr, "", "backspace removes the multi-byte √")
end)

T.test("keypad: ± toggles the last number, errors keep the input", function()
  local st = E.new_state()
  for _, k in ipairs({"5", "×", "3"}) do E.press(st, k) end
  E.press(st, "±")
  T.eq(st.expr, "5×-3")
  E.press(st, "±")
  T.eq(st.expr, "5×3")
  E.press(st, "C")
  for _, k in ipairs({"5", "-", "3", "±"}) do E.press(st, k) end
  T.eq(st.expr, "5--3")
  E.press(st, "=")
  T.eq(st.shown, "8")
  E.press(st, "C")
  for _, k in ipairs({"1", "÷", "0", "="}) do E.press(st, k) end
  T.eq(st.err, E.ERR.div0)
  T.eq(st.expr, "1÷0")
end)

T.test("history keeps the last 10", function()
  local st = E.new_state()
  for i = 1, 12 do
    E.press(st, "C")
    E.press(st, tostring(i % 10))
    E.press(st, "=")
  end
  T.eq(#st.history, 10)
  T.eq(st.history[1].result, "2")
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
  local m = T.measure(E.evaluate, "((1+2)×3-4÷5)^2+√(16)×-2%")
  T.metric(APP, "eval_instr", m.instr, "VM instr (26-char expression)")
end)
