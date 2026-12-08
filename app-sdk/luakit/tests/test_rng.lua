-- Tests for luakit/rng.lua (host only).
local T = ...
local R = T.load("luakit/rng.lua")

T.test("static check: no forbidden library use", function()
  local bad = T.static_check("luakit/rng.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("same seed gives the same sequence; different seeds differ", function()
  local a, b, c = R.new(42), R.new(42), R.new(43)
  local diff = 0
  for _ = 1, 100 do
    local x, y, z = a:next(), b:next(), c:next()
    T.eq(x, y)
    if x ~= z then diff = diff + 1 end
  end
  T.ok(diff > 95)
end)

T.test("string seeds are deterministic", function()
  local a, b = R.new("2026-11-21"), R.new("2026-11-21")
  for _ = 1, 20 do T.eq(a:int(1, 1000), b:int(1, 1000)) end
  T.ok(R.new("a"):next() ~= R.new("b"):next())
end)

T.test("int stays in range, both bounds reachable", function()
  local r = R.new(7)
  local seen = {}
  for _ = 1, 2000 do
    local v = r:int(-3, 3)
    T.ok(v >= -3 and v <= 3)
    T.eq(math.type(v), "integer")
    seen[v] = true
  end
  for v = -3, 3 do T.ok(seen[v], "value " .. v .. " never drawn") end
  T.eq(r:int(5, 5), 5)
  local one = r:int(6)
  T.ok(one >= 1 and one <= 6)
end)

T.test("int is roughly uniform (chi-square, d6, 60000 rolls, fixed seed)", function()
  local r = R.new(2026)
  local n, k = 60000, 6
  local c = {0, 0, 0, 0, 0, 0}
  for _ = 1, n do
    local v = r:int(1, k)
    c[v] = c[v] + 1
  end
  local e, chi = n / k, 0
  for i = 1, k do chi = chi + (c[i] - e) ^ 2 / e end
  -- 5 degrees of freedom: p = 0.001 at 20.5
  T.ok(chi < 20.5, "chi2 " .. chi)
end)

T.test("int over a non power-of-two large range is unbiased enough", function()
  local r = R.new(99)
  local n = 3 * 1000
  local low = 0
  for _ = 1, n do
    if r:int(0, 3 * (1 << 60) - 1) < (1 << 60) then low = low + 1 end
  end
  T.ok(math.abs(low / n - 1 / 3) < 0.05, "low share " .. low / n)
end)

T.test("float in [0,1)", function()
  local r = R.new(1)
  local sum = 0
  for _ = 1, 10000 do
    local f = r:float()
    T.ok(f >= 0 and f < 1)
    sum = sum + f
  end
  T.ok(math.abs(sum / 10000 - 0.5) < 0.02)
end)

T.test("shuffle is a permutation and deterministic", function()
  local t1, t2 = {}, {}
  for i = 1, 52 do t1[i] = i; t2[i] = i end
  R.new(5):shuffle(t1)
  R.new(5):shuffle(t2)
  local seen = {}
  for i = 1, 52 do
    T.eq(t1[i], t2[i])
    T.ok(not seen[t1[i]])
    seen[t1[i]] = true
  end
  local moved = 0
  for i = 1, 52 do if t1[i] ~= i then moved = moved + 1 end end
  T.ok(moved > 40)
end)

T.test("shuffle position distribution is uniform (first element, 3-card deck)", function()
  local r = R.new(11)
  local c = {}
  for _ = 1, 6000 do
    local t = {1, 2, 3}
    r:shuffle(t)
    local key = t[1] * 100 + t[2] * 10 + t[3]
    c[key] = (c[key] or 0) + 1
  end
  local perms = 0
  for _, v in pairs(c) do
    perms = perms + 1
    T.ok(math.abs(v - 1000) < 150, "perm count " .. v)
  end
  T.eq(perms, 6)
end)

T.test("save / restore continues the same stream", function()
  local a = R.new(123)
  for _ = 1, 10 do a:next() end
  local s = a:save()
  T.eq(#s, 64)
  local b = assert(R.restore(s))
  for _ = 1, 50 do T.eq(a:next(), b:next()) end
  T.eq(R.restore("zz"), nil)
  T.eq(R.restore(string.rep("0", 64)), nil)
end)

T.test("bad arguments raise", function()
  local r = R.new(1)
  T.raises(function() r:int(3, 1) end, "lo <= hi")
  T.raises(function() r:int(1.5, 3) end, "integers")
  T.raises(function() R.new({}) end, "seed")
end)

T.test("pick", function()
  local r = R.new(3)
  T.eq(r:pick({}), nil)
  local t = {"a", "b", "c"}
  for _ = 1, 20 do
    local v = r:pick(t)
    T.ok(v == "a" or v == "b" or v == "c")
  end
end)
