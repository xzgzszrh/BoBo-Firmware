-- Tests for ink-slide/src/slide.lua (host only, deterministic).
local T = ...
local S = T.load("apps/ink-slide/src/slide.lua")
local R = T.load("luakit/rng.lua")

local function board(n, list) return {n = n, t = list, moves = 0} end

-- Parity test of solvability, independent of the engine.
local function solvable(g)
  local n, inv, row = g.n, 0, 0
  for i = 1, n * n do
    if g.t[i] == 0 then row = n - (i - 1) // n end
    for j = i + 1, n * n do
      if g.t[i] ~= 0 and g.t[j] ~= 0 and g.t[i] > g.t[j] then inv = inv + 1 end
    end
  end
  if n % 2 == 1 then return inv % 2 == 0 end
  return (inv + row) % 2 == 1
end

T.test("static check", function()
  local bad = T.static_check("apps/ink-slide/src/slide.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("push moves a whole row or column toward the blank", function()
  local g = board(3, {1, 2, 3, 4, 5, 6, 7, 8, 0})
  T.same(S.push(g, 7), {9, 8, 7})
  T.same(g.t, {1, 2, 3, 4, 5, 6, 0, 7, 8})
  T.same(S.push(g, 1), {7, 4, 1})
  T.same(g.t, {0, 2, 3, 1, 5, 6, 4, 7, 8})
  T.eq(S.push(g, 5), nil, "not in line")
  T.eq(S.push(g, 1), nil, "the blank itself")
  T.eq(g.moves, 2)
end)

T.test("slide names the direction the tile travels", function()
  local g = board(3, {1, 2, 3, 4, 0, 5, 6, 7, 8})
  T.same(S.slide(g, "left"), {5, 6})
  T.same(g.t, {1, 2, 3, 4, 5, 0, 6, 7, 8})
  T.eq(S.slide(g, "left"), nil, "nothing right of the blank")
  S.slide(g, "down")
  T.same(g.t, {1, 2, 0, 4, 5, 3, 6, 7, 8})
end)

T.test("deals are shuffled, solvable, and solve() detects the goal", function()
  for n = 3, 5 do
    for seed = 1, 15 do
      local g = S.new(n, R.new(seed * 31 + n))
      T.ok(not S.solved(g))
      T.ok(solvable(g), n .. "x" .. n .. " seed " .. seed)
      T.eq(g.moves, 0)
    end
  end
  local g = board(4, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0, 15})
  T.eq(S.placed(g), 14)
  S.slide(g, "left")
  T.ok(S.solved(g))
end)
