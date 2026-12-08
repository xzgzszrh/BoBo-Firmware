-- Tests for klotski/engine.lua and levels.lua (host only, deterministic).
local T = ...
local E = T.load("apps/klotski/engine.lua")
local LEVELS = T.load("apps/klotski/levels.lua")
local R = T.load("luakit/rng.lua")
local APP = "klotski"
local CLASSIC = {"ACCB", "ACCB", "DEEF", "DGHF", "I..J"}

local function level(id)
  for _, l in ipairs(LEVELS) do if l.id == id then return l end end
end

T.test("static check (engine and level data)", function()
  for _, f in ipairs({"engine.lua", "levels.lua"}) do
    local bad = T.static_check("apps/" .. APP .. "/" .. f)
    T.eq(#bad, 0, f .. ": " .. table.concat(bad, ", "))
  end
end)

T.test("layout validator", function()
  T.ok(E.parse(CLASSIC))
  local cases = {
    {{"ACCB", "ACCB", "DEEF", "DGHF"}, "5 rows"},
    {{"ACCB", "ACCB", "DEEF", "DGHF", "I.J"}, "4 cells"},
    {{"ACCB", "ACCB", "DEEF", "DGHF", "IIIJ"}, "bad size"},
    {{"ACCB", "AC.B", "DEEF", "DGHF", "I.CJ"}, "rectangle"},
    {{"ACCB", "ACCB", "DEEF", "DGHF", "IKKJ"}, "two empty"},
    {{"AABB", "AABB", "DEEF", "DGHF", "I..J"}, "one 2x2"},
  }
  for _, c in ipairs(cases) do
    local p, err = E.parse(c[1])
    T.eq(p, nil)
    T.ok(err:find(c[2], 1, true), "error '" .. tostring(err) .. "' should mention " .. c[2])
  end
end)

T.test("code / layout round trip", function()
  for _, l in ipairs(LEVELS) do
    local code = E.code_of(assert(E.parse(l.rows)))
    local again = E.code_of(assert(E.parse(E.layout_of(code))))
    T.eq(again, code, l.id)
  end
end)

T.test("横刀立马: optimum 81 moves, 25955 reachable states", function()
  local code = E.code_of(assert(E.parse(CLASSIC)))
  local path, states = E.solve(code)
  T.eq(#path - 1, 81)
  T.ok(E.is_solved_code(path[#path]))
  T.eq(E.reachable(code), 25955)
  T.metric(APP, "classic_bfs_states", states, "states until solved")
end)

T.test("every stored solution replays, is optimal and matches min", function()
  for _, l in ipairs(LEVELS) do
    local code = E.code_of(assert(E.parse(l.rows)))
    local path = assert(E.replay(code, l.sol), l.id .. " replay")
    T.eq(#path - 1, l.min, l.id .. " length")
    T.ok(E.is_solved_code(path[#path]), l.id .. " ends solved")
    local best = E.solve(code)
    T.eq(#best - 1, l.min, l.id .. " optimal")
  end
  T.ok(#LEVELS >= 8)
  T.eq(level("hdlm").min, 81)
end)

T.test("replay rejects an illegal move", function()
  local code = E.code_of(assert(E.parse(CLASSIC)))
  local path, bad = E.replay(code, "ab") -- cell 1 -> cell 2 is occupied
  T.eq(path, nil)
  T.eq(bad, 1)
end)

T.test("game: slides, move counting, undo, dirty cells", function()
  local g = E.new_game(CLASSIC)
  T.eq(g.pieces[E.piece_at(g, 1, 1)].name, "曹操")
  local s1 = E.piece_at(g, 1, 3) -- soldier above the gap
  T.eq(g.pieces[s1].kind, "S")
  T.eq(E.can_slide(g, s1, "up"), false)
  T.eq(E.can_slide(g, E.piece_at(g, 1, 1), "down"), false)
  local ok, dirty = E.slide(g, s1, "down")
  T.ok(ok)
  T.eq(#dirty, 2)
  T.eq(g.moves, 1)
  T.ok(E.slide(g, s1, "right")) -- same piece keeps going: still one move
  T.eq(g.moves, 1)
  local s2 = E.piece_at(g, 2, 3)
  T.ok(E.slide(g, s2, "left"))
  T.eq(g.moves, 2)
  T.ok(E.undo(g))
  T.eq(g.moves, 1)
  T.ok(E.undo(g))
  T.ok(E.undo(g))
  T.eq(g.moves, 0)
  T.eq(E.code(g), g.start)
  T.eq(E.undo(g), false)
end)

T.test("hint follows the stored path and solves every warm-up", function()
  for _, id in ipairs({"wu1", "wu2", "wu3"}) do
    local l = level(id)
    local g = E.new_game(l.rows)
    local index = E.path_index(assert(E.replay(g.start, l.sol)))
    local steps = 0
    while not E.solved(g) and steps < 200 do
      local h = assert(E.hint(g, {index = index}))
      T.ok(E.move_to(g, h.piece, h.x, h.y))
      steps = steps + 1
    end
    T.ok(E.solved(g))
    T.eq(steps, l.min, id)
  end
end)

T.test("hint finds its way back after random detours (bounded)", function()
  local l = level("hdlm")
  local worst_states, worst_instr, worst_alloc = 0, 0, 0
  for seed = 1, 12 do
    local rng = R.new(seed)
    local g = E.new_game(l.rows)
    local index = E.path_index(assert(E.replay(g.start, l.sol)))
    -- wander 2..6 random moves
    for _ = 1, rng:int(2, 6) do
      local buf = {}
      local n = E.expand(E.code(g), buf, 0)
      local target = buf[rng:int(1, n)]
      local kind, from, to = E.diff_move(E.code(g), target)
      for k, p in ipairs(g.pieces) do
        if p.kind == kind and p.x == from[2] and p.y == from[3] then
          T.ok(E.move_to(g, k, to[2], to[3]))
          break
        end
      end
    end
    local m = T.measure(E.hint, g, {index = index, max_states = 4000})
    local h = m.results[1]
    T.ok(h, "hint after detour, seed " .. seed .. ": " .. tostring(m.results[2]))
    T.ok(h.left >= 1)
    if m.instr > worst_instr then worst_instr = m.instr end
    if m.alloc_kb > worst_alloc then worst_alloc = m.alloc_kb end
  end
  T.metric(APP, "hint_detour_instr_max", worst_instr, "VM instr (max_states 4000)")
  T.metric(APP, "hint_detour_alloc_kb_max", worst_alloc, "KiB (GC off)")
  local _ = worst_states
end)

T.test("hint without a stored path respects max_states", function()
  local g = E.new_game(CLASSIC)
  local h, why = E.hint(g, {max_states = 500})
  T.eq(h, nil)
  T.eq(why, "limit")
  local m = T.measure(E.hint, g, {max_states = 4000})
  T.eq(m.results[1], nil)
  T.metric(APP, "hint_cap4000_instr", m.instr, "VM instr (limit reached)")
  T.metric(APP, "hint_cap4000_alloc_kb", m.alloc_kb, "KiB (GC off)")
  local d = T.measure(E.hint, g)
  T.eq(d.results[1], nil)
  T.metric(APP, "hint_default_cap_instr", d.instr, "VM instr (default cap 1500, limit reached)")
  T.metric(APP, "hint_default_cap_alloc_kb", d.alloc_kb, "KiB (GC off)")
end)

T.test("encode / decode", function()
  local g = E.new_game(CLASSIC)
  E.slide(g, E.piece_at(g, 1, 3), "down")
  local s = E.encode(g, "hdlm")
  local h, id = E.decode(s, CLASSIC)
  T.eq(id, "hdlm")
  T.eq(E.code(h), E.code(g))
  T.eq(h.moves, 1)
  T.eq(E.decode("kzv1;hdlm;0;00", CLASSIC), nil)
  T.eq(E.decode("kzv1;hdlm;0;" .. string.rep("00", 10), CLASSIC), nil, "overlap")
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
  T.metric(APP, "levels_kb", (T.module_kb("apps/" .. APP .. "/levels.lua")), "KiB")
  local m = T.measure(function() return E.new_game(CLASSIC) end)
  T.metric(APP, "state_kb", m.retained_kb, "KiB")
end)
