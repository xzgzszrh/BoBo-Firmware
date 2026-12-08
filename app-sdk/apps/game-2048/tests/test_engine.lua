-- Tests for game-2048/engine.lua (host only, deterministic).
local T = ...
local E = T.load("apps/game-2048/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "game-2048"

local function board(rows)
  local g = E.new(#rows)
  local i = 0
  for _, row in ipairs(rows) do
    for _, v in ipairs(row) do
      i = i + 1
      g.cells[i] = v
    end
  end
  return g
end

-- An rng whose int() always returns the lowest value: spawns go to the first
-- empty cell and are 2s (int(1,10) == 1 would be a 4, so return hi there).
local function fixed_rng()
  return {int = function(_, lo, hi) if hi == 10 then return 10 end return lo end}
end

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("slide_line merges once per tile", function()
  local cases = {
    {{2, 2, 2, 2}, {4, 4, 0, 0}, 8, true},
    {{2, 2, 4, 0}, {4, 4, 0, 0}, 4, true},
    {{4, 4, 8, 0}, {8, 8, 0, 0}, 8, true},
    {{2, 0, 2, 4}, {4, 4, 0, 0}, 4, true},
    {{0, 0, 0, 2}, {2, 0, 0, 0}, 0, true},
    {{2, 4, 8, 16}, {2, 4, 8, 16}, 0, false},
    {{0, 0, 0, 0}, {0, 0, 0, 0}, 0, false},
    {{8, 8, 8, 0}, {16, 8, 0, 0}, 16, true},
    {{2, 2, 0, 2}, {4, 2, 0, 0}, 4, true},
  }
  for _, c in ipairs(cases) do
    local out, gained, moved = E.slide_line(c[1], 4)
    T.same(out, c[2])
    T.eq(gained, c[3])
    T.eq(moved, c[4])
  end
end)

T.test("move in all four directions", function()
  local rows = {
    {2, 0, 2, 0},
    {0, 4, 0, 4},
    {2, 0, 0, 0},
    {0, 0, 0, 2},
  }
  local g = board(rows)
  local ok, info = E.move(g, "left", fixed_rng())
  T.ok(ok)
  T.eq(info.gained, 12)
  -- after left: row1 4 0 0 0, row2 8 0 0 0, row3 2 0 0 0, row4 2 0 0 0; spawn at first empty (idx 2)
  T.same(g.cells, {4, 2, 0, 0, 8, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0})
  T.eq(info.spawned, 2)

  g = board(rows)
  E.move(g, "right", fixed_rng())
  T.same(g.cells, {2, 0, 0, 4, 0, 0, 0, 8, 0, 0, 0, 2, 0, 0, 0, 2})

  g = board(rows)
  E.move(g, "up", fixed_rng())
  -- col1: 2,0,2,0 -> 4 ; col2: 0,4,0,0 -> 4 ; col3: 2,0,0,0 -> 2 ; col4: 0,4,0,2 -> 4,2
  T.same(g.cells, {4, 4, 2, 4, 2, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0})

  g = board(rows)
  E.move(g, "down", fixed_rng())
  T.same(g.cells, {2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 4, 2, 2})
end)

T.test("no-op move does not spawn or count", function()
  local g = board({{2, 4, 2, 4}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}})
  local before = table.concat(g.cells, ",")
  T.eq(E.move(g, "up", fixed_rng()), false)
  T.eq(E.move(g, "left", fixed_rng()), false)
  T.eq(table.concat(g.cells, ","), before)
  T.eq(g.moves, 0)
end)

T.test("changed list covers exactly the cells that differ", function()
  local rng = R.new(77)
  local g = E.start(rng)
  for step = 1, 300 do
    local before = {}
    for i = 1, 16 do before[i] = g.cells[i] end
    local dir = ({"left", "up", "right", "down"})[step % 4 + 1]
    local ok, info = E.move(g, dir, rng)
    if ok then
      local set, differ = {}, 0
      for _, i in ipairs(info.changed) do set[i] = true end
      for i = 1, 16 do
        T.eq(set[i] == true, before[i] ~= g.cells[i], "cell " .. i .. " step " .. step)
        if before[i] ~= g.cells[i] then differ = differ + 1 end
      end
      T.eq(#info.changed, differ, "no duplicates")
    end
    if g.over then break end
  end
end)

T.test("spawn picks empty cells only, 2:4 about 9:1", function()
  local rng = R.new(5)
  local fours, total = 0, 20000
  for _ = 1, total do
    local g = E.new(4)
    for i = 1, 15 do g.cells[i] = 8 end
    local idx, v = E.spawn(g, rng)
    T.eq(idx, 16)
    if v == 4 then fours = fours + 1 else T.eq(v, 2) end
  end
  T.ok(math.abs(fours / total - 0.1) < 0.01, "share of 4s " .. fours / total)
  local full = E.new(4)
  for i = 1, 16 do full.cells[i] = 2 end
  T.eq(E.spawn(full, rng), nil)
end)

T.test("start puts exactly two tiles", function()
  local g = E.start(R.new(1))
  local n = 0
  for i = 1, 16 do if g.cells[i] ~= 0 then n = n + 1 end end
  T.eq(n, 2)
end)

T.test("game over and win detection", function()
  local g = board({{2, 4, 2, 4}, {4, 2, 4, 2}, {2, 4, 2, 4}, {4, 2, 4, 2}})
  T.eq(E.can_move(g), false)
  local g2 = board({{1024, 1024, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}})
  local ok, info = E.move(g2, "left", fixed_rng())
  T.ok(ok)
  T.ok(info.just_won)
  T.ok(g2.won)
  T.eq(g2.score, 2048)
  -- a board that becomes stuck after the spawn
  local g3 = board({{2, 4, 2, 4}, {4, 2, 4, 2}, {2, 4, 2, 4}, {4, 2, 8, 8}})
  E.move(g3, "left", {int = function(_, lo, hi) if hi == 10 then return 10 end return lo end})
  -- row4 -> 4,2,16,0 then a 2 at index 16: 4,2,16,2 - still no merges
  T.eq(g3.over, true)
end)

T.test("random play stays consistent; score equals the sum of merges", function()
  local rng = R.new(2048)
  local g = E.start(rng)
  local gained = 0
  local dirs = {"left", "down", "right", "up"}
  local steps = 0
  while not g.over and steps < 5000 do
    steps = steps + 1
    local ok, info = E.move(g, dirs[rng:int(1, 4)], rng)
    if ok then gained = gained + info.gained end
  end
  T.ok(g.over, "random game ends")
  T.eq(g.score, gained)
  local sum = 0
  for i = 1, 16 do sum = sum + g.cells[i] end
  T.ok(sum >= 2 * (g.moves + 2) and sum <= 4 * (g.moves + 2))
end)

T.test("encode / decode round trip and rejects junk", function()
  local rng = R.new(9)
  local g = E.start(rng, 4, 500)
  for _ = 1, 30 do E.move(g, ({"left", "up", "right", "down"})[rng:int(1, 4)], rng) end
  local s = E.encode(g)
  T.ok(#s < 200, "save size " .. #s)
  local h = assert(E.decode(s))
  T.same(h.cells, g.cells)
  T.eq(h.score, g.score)
  T.eq(h.best, g.best)
  T.eq(h.moves, g.moves)
  T.eq(E.decode("2048v1;4;0;0;0;0;3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"), nil)
  T.eq(E.decode("2048v1;4;0;0;0;0;2,2"), nil)
  T.eq(E.decode("nope"), nil)
  T.eq(E.decode(nil), nil)
end)

T.test("bad direction raises", function()
  T.raises(function() E.move(E.new(4), "diag", fixed_rng()) end, "bad direction")
end)

T.test("metrics", function()
  local kb = T.module_kb("apps/" .. APP .. "/engine.lua")
  T.metric(APP, "module_kb", kb, "KiB")
  local rng = R.new(1)
  local m = T.measure(function() return E.start(rng) end)
  T.metric(APP, "state_kb", m.retained_kb, "KiB")
  local g = m.results[1]
  local worst = 0
  for i = 1, 200 do
    local mm = T.measure(E.move, g, ({"left", "up", "right", "down"})[i % 4 + 1], rng)
    if mm.instr > worst then worst = mm.instr end
    if g.over then break end
  end
  T.metric(APP, "move_instr_max", worst, "VM instr")
end)
