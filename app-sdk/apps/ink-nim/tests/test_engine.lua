-- Tests for ink-nim/src/nim.lua (host only, deterministic): best() against an exhaustive game search.
local T = ...
local N = T.load("apps/ink-nim/src/nim.lua")
local R = T.load("luakit/rng.lua")

-- Does the player to move win from heaps h (copied)? Exhaustive, memoized.
local memo = {}
local function wins(h, misere)
  local key = table.concat(h, ",") .. (misere and "m" or "n")
  if memo[key] ~= nil then return memo[key] end
  local total = 0
  for _, v in ipairs(h) do total = total + v end
  local r
  if total == 0 then
    r = misere -- the previous player took the last stone
  else
    r = false
    for p = 1, #h do
      for k = 1, h[p] do
        h[p] = h[p] - k
        local opp = wins(h, misere)
        h[p] = h[p] + k
        if not opp then r = true end
      end
    end
  end
  memo[key] = r
  return r
end

local function each_position(layout, fn)
  local h = {}
  local function rec(i)
    if i > #layout then return fn(h) end
    for v = 0, layout[i] do h[i] = v; rec(i + 1) end
  end
  rec(1)
end

T.test("static check", function()
  local bad = T.static_check("apps/ink-nim/src/nim.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("best() is perfect in normal and misere play", function()
  for _, misere in ipairs({false, true}) do
    each_position({1, 3, 5, 7}, function(h)
      local total = h[1] + h[2] + h[3] + h[4]
      if total == 0 then return end
      local g = {h = {h[1], h[2], h[3], h[4]}, misere = misere}
      local p, k = N.best(g)
      local key = table.concat(h, ",")
      if wins(g.h, misere) then
        T.ok(p and k >= 1 and k <= h[p], "winning move expected at " .. key)
        g.h[p] = g.h[p] - k
        T.eq(wins(g.h, misere), false, "move must leave a lost position at " .. key .. (misere and " misere" or ""))
      else
        T.eq(p, nil, "lost position " .. key)
      end
    end)
  end
end)

T.test("take / winner / undo", function()
  local g = N.new(1, false, 2, false) -- 1, 3, 5
  N.take(g, 3, 3)                     -- leaves 1, 3, 2: xor 0
  T.eq(g.turn, "ai")
  T.eq(N.best(g), nil, "the device is lost")
  local p, k = N.ai(g, R.new(1))
  T.ok(p and k == 1, "a lost device takes one stone")
  N.take(g, p, k)
  T.eq(#g.hist, 1)
  T.ok(N.undo(g))
  T.same(g.h, {1, 3, 5})
  T.eq(g.turn, "you")
  T.eq(N.undo(g), false)
  g = {h = {0, 0, 1}, misere = false, turn = "you", hist = {}}
  N.take(g, 3, 1)
  T.eq(N.winner(g), "you")
  g = {h = {0, 0, 1}, misere = true, turn = "you", hist = {}}
  N.take(g, 3, 1)
  T.eq(N.winner(g), "ai")
end)

T.test("perfect device never loses a won game; casual one sometimes does", function()
  local function play(level, seed)
    local rng = R.new(seed)
    local g = N.new(3, false, level, true) -- 1,3,5,7 (xor 0): the device moves first from a lost position
    while not N.winner(g) do
      local p, k
      if g.turn == "ai" then p, k = N.ai(g, rng) else p, k = N.best(g) if not p then p, k = N.random_move(g, rng) end end
      N.take(g, p, k)
    end
    return N.winner(g)
  end
  for seed = 1, 10 do T.eq(play(2, seed), "you", "perfect player beats the device from a lost start") end
  local g = N.new(2, true, 2, true) -- 3,4,5 misere: device to move from a won position
  local rng = R.new(7)
  while not N.winner(g) do
    local p, k = N.ai(g, rng)
    if g.turn == "you" then p, k = N.random_move(g, rng) end
    N.take(g, p, k)
  end
  T.eq(N.winner(g), "ai")
end)
