-- Tests for sudoku/engine.lua (host only, deterministic seeds).
local T = ...
local E = T.load("apps/sudoku/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "sudoku"

-- The classic example puzzle (Wikipedia "Sudoku") and its solution.
local P = "530070000600195000098000060800060003400803001700020006060000280000419005000080079"
local S = "534678912672195348198342567859761423426853791713924856961537284287419635345286179"

local function valid_solution(cells)
  if not E.is_solved(cells) then return false end
  for _, unit in ipairs(E.units()) do
    local seen = 0
    for _, i in ipairs(unit) do seen = seen | (1 << (cells[i] - 1)) end
    if seen ~= 0x1FF then return false end
  end
  return true
end

local function consistent(puzzle, solution)
  for i = 1, 81 do
    if puzzle[i] ~= 0 and puzzle[i] ~= solution[i] then return false end
  end
  return true
end

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("solves the classic puzzle", function()
  local sol = E.solve(E.decode(P))
  T.eq(E.encode(sol), S)
  T.ok(valid_solution(sol))
end)

T.test("count_solutions: unique, multiple, invalid", function()
  T.eq((E.count_solutions(E.decode(P))), 1)
  local empty = E.decode(string.rep("0", 81))
  T.eq((E.count_solutions(empty, 2)), 2)
  -- drop clues until a second solution appears
  local p = E.decode(P)
  local n = 1
  for i = 1, 81 do
    if p[i] ~= 0 then
      p[i] = 0
      n = E.count_solutions(p, 2)
      if n == 2 then break end
    end
  end
  T.eq(n, 2)
  local dup = E.decode(P)
  dup[2] = 5 -- two 5s in row 1
  T.eq((E.count_solutions(dup)), 0)
end)

T.test("budget aborts the search and reports it", function()
  local empty = E.decode(string.rep("0", 81))
  local n, _, nodes, aborted = E.count_solutions(empty, 1000000, 50)
  T.ok(aborted)
  T.ok(nodes <= 51)
  T.ok(n < 1000000)
end)

T.test("singles solver: classic puzzle is singles-solvable", function()
  local ok, cells = E.solve_singles(E.decode(P))
  T.ok(ok)
  T.eq(E.encode(cells), S)
  T.eq((E.grade(E.decode(P))), "medium") -- 30 clues
end)

T.test("random_solution yields valid grids, deterministic per seed", function()
  for seed = 1, 20 do
    local a = E.random_solution(R.new(seed))
    local b = E.random_solution(R.new(seed))
    T.ok(valid_solution(a))
    T.eq(E.encode(a), E.encode(b))
  end
  T.ok(E.encode(E.random_solution(R.new(1))) ~= E.encode(E.random_solution(R.new(2))))
end)

local stats = {}
for _, level in ipairs({"easy", "medium", "hard"}) do
  T.test("generator " .. level .. ": unique, consistent, graded", function()
    local hits, n = 0, 12
    local min_c, max_c, max_instr, max_steps, max_alloc = 99, 0, 0, 0, 0
    for seed = 1, n do
      local m = T.measure(E.generate, R.new(seed * 7919 + #level), level)
      local r = m.results[1]
      if m.instr > max_instr then max_instr = m.instr end
      if m.alloc_kb > max_alloc then max_alloc = m.alloc_kb end
      if r.steps > max_steps then max_steps = r.steps end
      local count, sol = E.count_solutions(r.puzzle, 2, 10000000)
      T.eq(count, 1, level .. " seed " .. seed .. " unique")
      T.eq(E.encode(sol), E.encode(r.solution))
      T.ok(valid_solution(r.solution))
      T.ok(consistent(r.puzzle, r.solution))
      T.eq(r.clues, E.clues(r.puzzle))
      T.eq((E.grade(r.puzzle)), r.grade)
      -- symmetric digging
      for i = 1, 81 do T.eq(r.puzzle[i] == 0, r.puzzle[82 - i] == 0) end
      if r.grade == level then hits = hits + 1 end
      if r.clues < min_c then min_c = r.clues end
      if r.clues > max_c then max_c = r.clues end
    end
    stats[level] = {hits = hits, n = n}
    if level == "easy" then
      T.eq(hits, n)
      T.ok(min_c >= 36)
    elseif level == "medium" then
      T.ok(hits >= n - 1, "medium hits " .. hits)
      T.ok(min_c >= 30)
    else
      T.ok(hits >= n * 2 // 3, "hard hits " .. hits .. "/" .. n)
    end
    T.metric(APP, "gen_" .. level .. "_hit", hits .. "/" .. n, "requested grade reached")
    T.metric(APP, "gen_" .. level .. "_clues", min_c .. ".." .. max_c, "clues")
    T.metric(APP, "gen_" .. level .. "_instr_max", max_instr, "VM instr")
    T.metric(APP, "gen_" .. level .. "_steps_max", max_steps, "dig steps")
    T.metric(APP, "gen_" .. level .. "_alloc_kb_max", max_alloc, "KiB (GC off)")
  end)
end

T.test("generator is deterministic per seed and steps are resumable", function()
  local a = E.generate(R.new(31337), "hard")
  local g = E.generator(R.new(31337), "hard")
  local steps = 0
  while not g:step() do steps = steps + 1 end
  T.eq(E.encode(a.puzzle), E.encode(g.result.puzzle))
  T.ok(steps > 10)
  T.raises(function() E.generator(R.new(1), "insane") end, "unknown level")
end)

T.test("worst single generator step stays bounded", function()
  local g = E.generator(R.new(4242), "hard")
  local worst = 0
  local done = false
  while not done do
    local m = T.measure(function() return g:step() end)
    done = m.results[1]
    if m.instr > worst then worst = m.instr end
  end
  T.metric(APP, "gen_hard_step_instr_max", worst, "VM instr / step")
  T.ok(worst < 20000000)
end)

T.test("UI helpers: candidates, conflicts, notes", function()
  local p = E.decode(P)
  -- r1c3 (index 3): row has 5,3,7; column has 8; box has 5,3,6,9,8
  T.same(E.digits_of(E.candidates(p, 3)), {1, 2, 4})
  T.eq(next(E.conflicts(p)), nil)
  p[3] = 5
  local bad = E.conflicts(p)
  T.ok(bad[1] and bad[3])
  local notes = {}
  for i = 1, 81 do notes[i] = (i * 37) & 0x1FF end
  local s = E.encode_notes(notes)
  T.eq(#s, 243)
  T.same(E.decode_notes(s), notes)
  T.eq(E.decode("123"), nil)
  T.ok(E.decode(string.rep(".", 81)))
end)

T.test("metrics", function()
  local kb = T.module_kb("apps/" .. APP .. "/engine.lua")
  T.metric(APP, "module_kb", kb, "KiB (incl. lookup tables)")
  local m = T.measure(E.solve, E.decode(P))
  T.metric(APP, "solve_classic_instr", m.instr, "VM instr")
end)
