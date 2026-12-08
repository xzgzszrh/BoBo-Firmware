-- Tests for gomoku/engine.lua (host only, deterministic).
local T = ...
local E = T.load("apps/gomoku/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "gomoku"
local S = E.SHAPES

-- Board from rows: "x" black, "o" white, "." empty. turn = who moves next.
local function board(rows, turn)
  local n = #rows
  local g = E.new(n)
  for y = 1, n do
    for x = 1, n do
      local ch = rows[y]:sub(x, x)
      if ch ~= "." then
        local i = (y - 1) * n + x
        g.turn = ch == "x" and E.BLACK or E.WHITE
        assert(E.place(g, i))
      end
    end
  end
  g.turn = turn or E.BLACK
  return g
end

local function at(g, x, y) return (y - 1) * g.n + x end -- 1-based x, y

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("five in a row wins in every direction, overlines too", function()
  local lines = {
    {{1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}}, -- horizontal at the edge
    {{9, 3}, {9, 4}, {9, 5}, {9, 6}, {9, 7}}, -- vertical
    {{3, 3}, {4, 4}, {5, 5}, {6, 6}, {7, 7}}, -- diagonal
    {{11, 1}, {10, 2}, {9, 3}, {8, 4}, {7, 5}}, -- anti-diagonal
  }
  for _, line in ipairs(lines) do
    local g = E.new(11)
    for k, p in ipairs(line) do
      g.turn = E.BLACK
      local ok, win = E.place(g, at(g, p[1], p[2]))
      T.ok(ok)
      if k < 5 then T.eq(win, nil) else T.ok(win, "five wins") end
    end
    T.eq(g.winner, E.BLACK)
  end
  local g = E.new(11)
  for _, x in ipairs({1, 2, 3, 5, 6}) do
    g.turn = E.WHITE
    E.place(g, at(g, x, 4))
  end
  T.eq(g.winner, nil)
  g.turn = E.WHITE
  local _, win = E.place(g, at(g, 4, 4)) -- makes six
  T.ok(win)
  T.eq(g.winner, E.WHITE)
end)

T.test("illegal moves are refused; undo restores", function()
  local g = E.new(9)
  T.ok(E.place(g, 41))
  T.eq(select(2, E.place(g, 41)), "occupied")
  T.eq(select(2, E.place(g, 0)), "off board")
  T.eq(select(2, E.place(g, 82)), "off board")
  T.eq(g.turn, E.WHITE)
  T.ok(E.undo(g))
  T.eq(g.cells[41], E.EMPTY)
  T.eq(g.turn, E.BLACK)
  T.eq(g.count, 0)
  for i = 1, 81 do T.eq(g.near[i], 0) end
  T.eq(E.undo(g), false)
end)

T.test("shape classification", function()
  local g = board({
    ".........",
    ".xxx.....", -- placing at (5,2) -> open four? no: .xxx_ -> xxxx with (1,2) empty and (6,2) empty
    ".........",
    "oxxx.....", -- closed: placing (5,4) -> four (one side blocked)
    ".........",
    ".xx.x....", -- broken: placing (4,6) -> xxxx open? (1,6) and (6,6) empty -> open four
    ".........",
    "..x.x....", -- placing (4,8) -> .xxx. with room -> open three
    ".........",
  })
  T.eq(E._shape(g, at(g, 5, 2), 1, E.BLACK), S.OPEN4)
  T.eq(E._shape(g, at(g, 5, 4), 1, E.BLACK), S.FOUR)
  T.eq(E._shape(g, at(g, 4, 6), 1, E.BLACK), S.OPEN4)
  T.eq(E._shape(g, at(g, 4, 8), 1, E.BLACK), S.OPEN3)
  -- split three: placing (2,8) -> .xx.x. pattern (x at 2,3,5)
  T.eq(E._shape(g, at(g, 2, 8), 1, E.BLACK), S.OPEN3)
  -- broken four: placing (7,6) -> xx.x.x ? (2,3,5,7) -> not four; placing (4,6) done above
  local g2 = board({
    ".......",
    "xxx.x..",
    ".......",
    ".......",
    ".......",
    ".......",
    ".......",
  })
  T.eq(E._shape(g2, at(g2, 4, 2), 1, E.BLACK), S.FIVE)
  T.eq(E._shape(g2, at(g2, 6, 2), 1, E.BLACK), S.FOUR) -- xxx.xx: one move from five
end)

T.test("AI takes an immediate win", function()
  local g = board({
    ".........",
    ".........",
    "..oooo...",
    ".........",
    "..xxx....",
    "...x.....",
    ".........",
    ".........",
    ".........",
  }, E.WHITE)
  local i, info = E.ai_move(g, {level = "normal"})
  T.ok(i == at(g, 2, 3) or i == at(g, 7, 3))
  T.eq(info.reason, "win")
end)

T.test("AI blocks a closed four and an open three", function()
  local g = board({
    ".........",
    ".........",
    "..xxxx...",
    ".o.......",
    "..o......",
    ".........",
    ".........",
    ".........",
    ".........",
  }, E.WHITE)
  -- black threatens (2,3) and (7,3): both ends open is an open four; make it closed
  g.turn = E.WHITE
  E.place(g, at(g, 2, 3))
  g.turn = E.WHITE
  local i = E.ai_move(g, {level = "normal"})
  T.eq(i, at(g, 7, 3), "block the four")

  local g2 = board({
    ".........",
    ".........",
    ".........",
    "...xxx...",
    ".........",
    "....o....",
    ".........",
    ".........",
    ".........",
  }, E.WHITE)
  local j = E.ai_move(g2, {level = "normal"})
  local ok = j == at(g2, 3, 4) or j == at(g2, 7, 4) or j == at(g2, 2, 4) or j == at(g2, 8, 4)
  T.ok(ok, "blocks the open three, got " .. tostring(j))
end)

T.test("AI prefers its own win to blocking", function()
  local g = board({
    ".........",
    ".xxxx....",
    ".........",
    ".oooo....",
    ".........",
    ".........",
    ".........",
    ".........",
    ".........",
  }, E.WHITE)
  local i, info = E.ai_move(g, {level = "normal"})
  T.ok(i == at(g, 1, 4) or i == at(g, 6, 4), "white wins instead of blocking")
  T.eq(info.reason, "win")
end)

T.test("opening move is the centre; replies stay near", function()
  local g = E.new(15)
  local i = E.ai_move(g)
  T.eq(i, 113)
  E.place(g, i)
  local j = E.ai_move(g)
  local x1, y1 = E.xy(g, i)
  local x2, y2 = E.xy(g, j)
  T.ok(math.max(math.abs(x1 - x2), math.abs(y1 - y2)) <= 2)
end)

local function play(level_b, level_w, seed)
  local rng = R.new(seed)
  local g = E.new(15)
  local worst, total = 0, 0
  -- a random opening stone for variety
  E.place(g, rng:int(90, 136))
  while not g.winner do
    local lvl = g.turn == E.BLACK and level_b or level_w
    local i, info = E.ai_move(g, {level = lvl, rng = rng})
    if info.evals > worst then worst = info.evals end
    total = total + 1
    T.ok(E.place(g, i))
  end
  return g, worst
end

T.test("self-play terminates; evaluations stay within budget", function()
  for seed = 1, 6 do
    local g, worst = play("easy", "normal", seed)
    T.ok(g.winner ~= nil)
    T.ok(worst <= 2 * 225, "evals " .. worst)
  end
end)

T.test("AI beats a random-near player", function()
  local wins = 0
  for seed = 1, 20 do
    local rng = R.new(seed + 100)
    local g = E.new(15)
    E.place(g, 113)
    while not g.winner do
      if g.turn == E.WHITE then
        E.place(g, (E.ai_move(g, {level = "normal", rng = rng})))
      else
        local list = {}
        for k = 1, 225 do if g.cells[k] == 0 and g.near[k] > 0 then list[#list + 1] = k end end
        E.place(g, list[rng:int(1, #list)])
      end
    end
    if g.winner == E.WHITE then wins = wins + 1 end
  end
  T.ok(wins >= 19, "AI wins " .. wins .. "/20")
end)

T.test("two levels only: the removed 'hard' (2.6 user decision) plays the normal move", function()
  for seed = 1, 4 do
    local rng = R.new(seed * 7)
    local g = E.new(15)
    E.place(g, rng:int(90, 136))
    for _ = 1, 12 do
      if g.winner then break end
      local i, info = E.ai_move(g, {level = "hard"})
      local j, info2 = E.ai_move(g, {level = "normal"})
      T.eq(i, j)
      T.ok(info.reason ~= "lookahead" and info.reason == info2.reason, "reason " .. tostring(info.reason))
      T.ok(E.place(g, i))
    end
  end
end)

T.test("deterministic per seed; encode / decode", function()
  local a = play("normal", "easy", 77)
  local b = play("normal", "easy", 77)
  T.eq(E.encode(a), E.encode(b))
  local s = E.encode(a)
  T.ok(#s <= 8 + 450)
  local h = assert(E.decode(s))
  T.same(h.cells, a.cells)
  T.eq(h.winner, a.winner)
  T.eq(E.decode("gmv1;15;zz"), nil)
  T.eq(E.decode("gmv1;15;0101"), nil, "same cell twice")
end)

T.test("metrics", function()
  local kb = T.module_kb("apps/" .. APP .. "/engine.lua")
  T.metric(APP, "module_kb", kb, "KiB")
  local rng = R.new(9)
  local g = E.new(15)
  E.place(g, 113)
  local worst_normal, worst_alloc = 0, 0
  for _ = 1, 40 do
    if g.winner then break end
    local m = T.measure(E.ai_move, g, {level = "normal", rng = rng})
    if m.instr > worst_normal then worst_normal = m.instr end
    if m.alloc_kb > worst_alloc then worst_alloc = m.alloc_kb end
    E.place(g, m.results[1])
  end
  T.metric(APP, "ai_normal_instr_max", worst_normal, "VM instr / move")
  T.metric(APP, "ai_normal_alloc_kb_max", worst_alloc, "KiB (GC off)")
  local m = T.measure(function() return E.new(15) end)
  T.metric(APP, "state_15x15_kb", m.retained_kb, "KiB")
end)
