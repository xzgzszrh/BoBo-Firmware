-- Tests for dice-draw/engine.lua (host only, fixed seeds).
local T = ...
local E = T.load("apps/dice-draw/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "dice-draw"

local function chi2(counts, expected)
  local s = 0
  for _, c in pairs(counts) do s = s + (c - expected) ^ 2 / expected end
  return s
end

T.test("static check (no math.random)", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("rolls stay in range and are reproducible", function()
  local a, b = R.new(7), R.new(7)
  for _, s in ipairs(E.SIDES) do
    local r1 = assert(E.roll(a, 10, s))
    local r2 = assert(E.roll(b, 10, s))
    T.same(r1.rolls, r2.rolls)
    local sum = 0
    for _, v in ipairs(r1.rolls) do
      T.ok(v >= 1 and v <= s)
      sum = sum + v
    end
    T.eq(r1.sum, sum)
  end
  T.eq(E.roll(a, 0, 6), nil)
  T.eq(E.roll(a, 11, 6), nil)
  T.eq(E.roll(a, 1, 7), nil)
end)

T.test("d6 and d20 are uniform (chi-square, p = 0.001)", function()
  local rng = R.new(2026)
  for _, spec in ipairs({{6, 60000, 20.52}, {20, 100000, 43.82}}) do
    local sides, n, limit = spec[1], spec[2], spec[3]
    local c = {}
    for f = 1, sides do c[f] = 0 end
    for _ = 1, n do
      local v = E.roll(rng, 1, sides).rolls[1]
      c[v] = c[v] + 1
    end
    local x = chi2(c, n / sides)
    T.ok(x < limit, "d" .. sides .. " chi2 " .. x)
  end
end)

T.test("sum of 2d6 has the triangular distribution", function()
  local rng = R.new(5)
  local n = 72000
  local c = {}
  for s = 2, 12 do c[s] = 0 end
  for _ = 1, n do
    local s = E.roll(rng, 2, 6).sum
    c[s] = c[s] + 1
  end
  for s = 2, 12 do
    local p = (6 - math.abs(s - 7)) / 36
    T.ok(math.abs(c[s] / n - p) < 0.006, "sum " .. s)
  end
end)

T.test("dice notation", function()
  T.same({E.parse("3d6")}, {3, 6, 0})
  T.same({E.parse("d20")}, {1, 20, 0})
  T.same({E.parse("2D10 + 3")}, {2, 10, 3})
  T.same({E.parse("4d6-1")}, {4, 6, -1})
  T.eq(E.parse("3d7"), nil)
  T.eq(E.parse("11d6"), nil)
  T.eq(E.parse("3d6+"), nil)
  T.eq(E.parse("abc"), nil)
  local r = assert(E.roll_notation(R.new(1), "2d10+3"))
  T.eq(r.total, r.sum + 3)
  T.eq(E.roll_notation(R.new(1), "x"), nil)
end)

T.test("coin and number range", function()
  local rng = R.new(3)
  local heads = 0
  for _ = 1, 20000 do if E.coin(rng) == "heads" then heads = heads + 1 end end
  T.ok(math.abs(heads / 20000 - 0.5) < 0.015)
  for _ = 1, 200 do
    local v = E.number(rng, 10, -5)
    T.ok(v >= -5 and v <= 10)
  end
  T.eq(E.number(rng, 1.5, 3), nil)
  T.eq(E.number(rng, 0, 2000000000), nil)
end)

T.test("draw without replacement", function()
  local rng = R.new(4)
  local opts = {"a", "b", "c", "d", "e"}
  for _ = 1, 200 do
    local p = assert(E.draw(rng, opts, 3))
    T.eq(#p, 3)
    T.ok(p[1] ~= p[2] and p[1] ~= p[3] and p[2] ~= p[3])
  end
  T.eq(#E.draw(rng, opts, 5), 5)
  T.eq(E.draw(rng, opts, 6), nil)
  T.eq(E.draw(rng, {}, 1), nil)
  -- single draws are uniform
  local c = {a = 0, b = 0, c = 0, d = 0, e = 0}
  for _ = 1, 50000 do
    local p = E.draw(rng, opts, 1)[1]
    c[p] = c[p] + 1
  end
  T.ok(chi2(c, 10000) < 18.47, "chi2") -- 4 dof
  T.same(E.draw(R.new(9), opts, 2), E.draw(R.new(9), opts, 2))
end)

T.test("weighted draw follows the weights", function()
  local rng = R.new(8)
  local items = {{"a", 1}, {"b", 3}, {"c", 0}, {"d", 6}}
  local c = {a = 0, b = 0, c = 0, d = 0}
  for _ = 1, 50000 do
    local v = E.weighted(rng, items)
    c[v] = c[v] + 1
  end
  T.eq(c.c, 0)
  T.ok(math.abs(c.a / 50000 - 0.1) < 0.01)
  T.ok(math.abs(c.b / 50000 - 0.3) < 0.01)
  T.ok(math.abs(c.d / 50000 - 0.6) < 0.01)
  T.eq(E.weighted(rng, {{"x", 0}}), nil)
  T.eq(E.weighted(rng, {{"x", -1}}), nil)
end)

T.test("lists: encode / decode / validation; presets are valid", function()
  for _, p in ipairs(E.PRESETS) do T.ok(E.check_list(p), p.id) end
  local list = {id = "lunch", title = "午饭", options = {"面", "饭", "饺子"}}
  local s = assert(E.encode_list(list))
  T.same(assert(E.decode_list("lunch", s)), list)
  T.eq((E.encode_list({id = "x", title = "t", options = {"a|b"}})), nil)
  T.eq((E.encode_list({id = "x", title = "t", options = {}})), nil)
  T.eq((E.encode_list({id = "x", title = string.rep("长", 17), options = {"a"}})), nil)
  local many = {}
  for i = 1, 30 do many[i] = string.rep("字", 16) .. "" end
  local big = assert(E.encode_list({id = "big", title = "满", options = many}))
  T.ok(#big <= 2048, "largest list fits one value: " .. #big)
  T.eq(E.decode_list("x", "nope"), nil)
end)

T.test("history keeps the newest 20", function()
  local h = {}
  for i = 1, 25 do E.remember(h, tostring(i)) end
  T.eq(#h, 20)
  T.eq(h[1], "25")
  T.eq(h[20], "6")
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
end)
