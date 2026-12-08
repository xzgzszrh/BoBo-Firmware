-- Tests for ink-lights/src/lights.lua (host only, deterministic).
local T = ...
local L = T.load("apps/ink-lights/src/lights.lua")
local R = T.load("luakit/rng.lua")

T.test("static check", function()
  local bad = T.static_check("apps/ink-lights/src/lights.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("press flips the cross, clipped at edges", function()
  local g = {n = 3, on = {0, 0, 0, 0, 0, 0, 0, 0, 0}}
  T.same(L.press(g, 5), {5, 2, 8, 4, 6})
  T.same(g.on, {0, 1, 0, 1, 1, 1, 0, 1, 0})
  T.same(L.press(g, 1), {1, 4, 2})
  T.same(g.on, {1, 0, 0, 0, 1, 1, 0, 1, 0})
  L.press(g, 1)
  L.press(g, 5)
  T.eq(L.lit(g), 0, "presses are their own inverse")
end)

T.test("new boards are lit and solvable; solving switches them off", function()
  for n = 3, 6 do
    for seed = 1, 20 do
      local g = L.new(n, R.new(seed * 7 + n))
      T.ok(L.lit(g) > 0)
      local sol = T.ok(L.solve(g), "solvable")
      for _, i in ipairs(sol) do L.press(g, i) end
      T.eq(L.lit(g), 0, n .. "x" .. n .. " seed " .. seed)
    end
  end
end)

T.test("solve reports unsolvable 5x5 patterns and solves any 3x3", function()
  -- On 5x5 the press matrix has a 2-dimensional kernel: a single light in a corner cannot be solved.
  local g = {n = 5, on = {}}
  for i = 1, 25 do g.on[i] = 0 end
  g.on[1] = 1
  T.eq(L.solve(g), nil)
  g = {n = 3, on = {1, 0, 0, 0, 0, 0, 0, 0, 0}}
  local sol = T.ok(L.solve(g), "3x3 press matrix is invertible")
  for _, i in ipairs(sol) do L.press(g, i) end
  T.eq(L.lit(g), 0)
end)

T.test("play / take_back keep moves and the board in step", function()
  local g = L.new(5, R.new(3))
  local start = table.concat(g.on)
  L.play(g, 7)
  L.play(g, 13)
  T.eq(g.moves, 2)
  T.same(L.take_back(g), L.neighbours(5, 13))
  L.take_back(g)
  T.eq(g.moves, 0)
  T.eq(table.concat(g.on), start)
  T.eq(L.take_back(g), nil)
end)
