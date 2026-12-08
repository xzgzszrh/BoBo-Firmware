-- Tests for unit-converter/engine.lua (host only).
local T = ...
local E = T.load("apps/unit-converter/engine.lua")
local APP = "unit-converter"

local function cv(v, cat, a, b) return assert(E.convert(v, cat, a, b)) end

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("tables are well formed", function()
  for _, cat in ipairs(E.CATEGORIES) do
    local seen, base_ok = {}, false
    for _, u in ipairs(cat.units) do
      T.ok(not seen[u.id], cat.id .. " duplicate " .. u.id)
      seen[u.id] = true
      T.ok(u.zh and u.sym, u.id .. " names")
      T.ok(u.f or (u.to_base and u.from_base), u.id .. " factor")
      if u.id == cat.base then
        base_ok = true
        T.eq(u.f, 1)
      end
    end
    T.ok(base_ok, cat.id .. " has its base unit")
  end
  T.ok(#E.CATEGORIES >= 8)
end)

T.test("known exact conversions", function()
  T.near(cv(1, "length", "mi", "km"), 1.609344, 1e-15)
  T.near(cv(1, "length", "in", "cm"), 2.54, 1e-15)
  T.near(cv(1, "length", "chi", "cm"), 100 / 3, 1e-15)
  T.near(cv(3, "length", "chi", "m"), 1, 1e-15)
  T.near(cv(1, "length", "li", "km"), 0.5, 1e-15)
  T.near(cv(1, "length", "nmi", "m"), 1852, 1e-15)
  T.near(cv(1, "mass", "jin", "g"), 500, 1e-15)
  T.near(cv(1, "mass", "jin", "liang"), 10, 1e-15)
  T.near(cv(1, "mass", "lb", "oz"), 16, 1e-14)
  T.near(cv(1, "mass", "kg", "lb"), 2.2046226218487757, 1e-14)
  T.near(cv(1, "area", "mu", "m2"), 666.6666666666666, 1e-14)
  T.near(cv(15, "area", "mu", "ha"), 1, 1e-14)
  T.near(cv(1, "area", "acre", "ft2"), 43560, 1e-12)
  T.near(cv(1, "volume", "usgal", "usfloz"), 128, 1e-13)
  T.near(cv(1, "volume", "uscup", "usfloz"), 8, 1e-13)
  T.near(cv(1, "speed", "kn", "kmh"), 1.852, 1e-14)
  T.near(cv(36, "speed", "kmh", "mps"), 10, 1e-14)
  T.near(cv(1, "energy", "kcal", "kj"), 4.184, 1e-15)
  T.near(cv(1, "data", "gib", "gb"), 1.073741824, 1e-15)
  T.near(cv(1, "data", "b", "bit"), 8, 1e-15)
  T.near(cv(1, "time", "wk", "h"), 168, 1e-15)
end)

T.test("temperatures (affine)", function()
  T.near(cv(100, "temperature", "c", "f"), 212, 1e-12)
  T.near(cv(-40, "temperature", "c", "f"), -40, 1e-12)
  T.near(cv(0, "temperature", "k", "c"), -273.15, 1e-12)
  T.near(cv(98.6, "temperature", "f", "c"), 37, 1e-12)
  T.near(cv(0, "temperature", "f", "k"), 255.37222222222223, 1e-12)
end)

T.test("round trips for every pair of units", function()
  local n = 0
  for _, cat in ipairs(E.CATEGORIES) do
    for _, a in ipairs(cat.units) do
      for _, b in ipairs(cat.units) do
        for _, v in ipairs({1, 123.456, -7.5, 1e-3}) do
          local there = cv(v, cat.id, a.id, b.id)
          local back = cv(there, cat.id, b.id, a.id)
          T.near(back, v, 1e-12, cat.id .. " " .. a.id .. "->" .. b.id)
          n = n + 1
        end
      end
    end
  end
  T.metric(APP, "round_trips_checked", n, "conversions")
end)

T.test("bad input", function()
  T.eq(E.convert(1, "length", "m", "kg"), nil)
  T.eq(E.convert(1, "nope", "m", "m"), nil)
  T.eq(E.convert(0 / 0, "length", "m", "m"), nil)
  T.eq(E.convert(1e308, "length", "km", "mm"), nil)
end)

T.test("formatting", function()
  T.eq(E.format(1.609344), "1.609344")
  T.eq(E.format(0.1 + 0.2), "0.3")
  T.eq(E.format(666.6666666666666), "666.6666667")
  T.eq(E.format(1e15), "1e15")
  T.eq(E.format(2.5e-8), "2.5e-8")
  T.eq(E.format(-40), "-40")
  T.eq(E.format(0), "0")
  T.eq(E.format(0 / 0), "—")
  local rows = E.table_for(1, "length", "m")
  T.eq(#rows, #E.category("length").units)
  T.eq(rows[3].text, "1")
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB (incl. tables)")
end)
