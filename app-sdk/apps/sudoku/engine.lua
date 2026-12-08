-- sudoku/engine.lua -- 9x9 sudoku: solver, unique-solution check, graded
-- generator, UI helpers (S5 M1). UI-independent single-file module: no
-- require, no globals, no io/os/load; randomness from an injected rng
-- (rng:int, rng:shuffle -- luakit/rng.lua).
--
-- Grid: cells[1..81], row-major, 0 = empty. Digit d is bit (1 << (d - 1)).
--
-- Difficulty (what the player needs, not just the clue count):
--   easy   >= 36 clues, solvable with singles (naked + hidden) only
--   medium 30..35 clues, solvable with singles only
--   hard   unique, NOT solvable with singles (needs pairs / chains / guessing)
-- A puzzle solvable with singles has exactly one solution (every step is
-- forced), so easy/medium digging needs no search; hard digging checks
-- uniqueness with the bounded solver.
--
-- Work is bounded and can be spread over several host callbacks:
--   local gen = M.generator(rng, "hard")
--   repeat local done = gen:step() until done   -- one dig attempt per step
--   gen.result -> {puzzle, solution, level, clues, grade, nodes, steps}

local M = {}

local ROW, COL, BOX = {}, {}, {}
local UNITS = {} -- 27 lists of 9 cell indices
local POP, DIGIT = {}, {}

do
  for i = 1, 81 do
    local r, c = (i - 1) // 9, (i - 1) % 9
    ROW[i], COL[i], BOX[i] = r, c, (r // 3) * 3 + c // 3
  end
  for u = 0, 26 do UNITS[u + 1] = {} end
  for i = 1, 81 do
    local rr, cc, bb = UNITS[ROW[i] + 1], UNITS[9 + COL[i] + 1], UNITS[18 + BOX[i] + 1]
    rr[#rr + 1] = i
    cc[#cc + 1] = i
    bb[#bb + 1] = i
  end
  for m = 0, 511 do
    local n, x = 0, m
    while x ~= 0 do
      n = n + (x & 1)
      x = x >> 1
    end
    POP[m] = n
  end
  for d = 1, 9 do DIGIT[1 << (d - 1)] = d end
end

M.ALL = 0x1FF
M.LEVELS = {
  easy = {min_clues = 36, target = 38, singles = true},
  medium = {min_clues = 30, target = 31, singles = true},
  hard = {min_clues = 17, target = 17, singles = false},
}

local function copy(t)
  local c = {}
  for i = 1, 81 do c[i] = t[i] end
  return c
end

-- Unit masks; nil when a digit repeats in a row, column or box.
local function masks(cells)
  local rows, cols, boxes = {}, {}, {}
  for u = 0, 8 do
    rows[u], cols[u], boxes[u] = 0, 0, 0
  end
  for i = 1, 81 do
    local v = cells[i]
    if v ~= 0 then
      local bit = 1 << (v - 1)
      local r, c, b = ROW[i], COL[i], BOX[i]
      if rows[r] & bit ~= 0 or cols[c] & bit ~= 0 or boxes[b] & bit ~= 0 then return nil end
      rows[r] = rows[r] | bit
      cols[c] = cols[c] | bit
      boxes[b] = boxes[b] | bit
    end
  end
  return rows, cols, boxes
end

-- Depth-first search with the minimum-remaining-values heuristic.
-- Returns count (stops at `limit`), the first solution found, nodes used and
-- whether the node budget ran out (then count is only a lower bound).
local function search(cells_in, limit, budget, rng)
  local cells = copy(cells_in)
  local rows, cols, boxes = masks(cells)
  if not rows then return 0, nil, 0, false end
  local empties, ne = {}, 0
  for i = 1, 81 do
    if cells[i] == 0 then
      ne = ne + 1
      empties[ne] = i
    end
  end
  local count, nodes, aborted, solution = 0, 0, false, nil
  local bits_at = {} -- one reusable digit list per depth (no per-node garbage)

  local function dfs(d)
    if d > ne then
      count = count + 1
      if count == 1 then solution = copy(cells) end
      return count >= limit
    end
    nodes = nodes + 1
    if nodes > budget then
      aborted = true
      return true
    end
    local best_k, best_mask, best_n = d, 0, 10
    for k = d, ne do
      local i = empties[k]
      local m = ~(rows[ROW[i]] | cols[COL[i]] | boxes[BOX[i]]) & 0x1FF
      local n = POP[m]
      if n < best_n then
        best_k, best_mask, best_n = k, m, n
        if n <= 1 then break end
      end
    end
    if best_n == 0 then return false end
    empties[d], empties[best_k] = empties[best_k], empties[d]
    local i = empties[d]
    local r, c, b = ROW[i], COL[i], BOX[i]
    local bits, nb = bits_at[d], 0
    if not bits then
      bits = {}
      bits_at[d] = bits
    end
    local m = best_mask
    while m ~= 0 do
      local bit = m & -m
      m = m ~ bit
      nb = nb + 1
      bits[nb] = bit
    end
    if rng and nb > 1 then rng:shuffle(bits, nb) end
    for k = 1, nb do
      local bit = bits[k]
      rows[r] = rows[r] | bit
      cols[c] = cols[c] | bit
      boxes[b] = boxes[b] | bit
      cells[i] = DIGIT[bit]
      local stop = dfs(d + 1)
      rows[r] = rows[r] ~ bit
      cols[c] = cols[c] ~ bit
      boxes[b] = boxes[b] ~ bit
      cells[i] = 0
      if stop then return true end
    end
    return false
  end

  dfs(1)
  return count, solution, nodes, aborted
end

-- Number of solutions, capped at `limit` (default 2). Second result: the
-- first solution; third: nodes; fourth: true when the budget ran out.
function M.count_solutions(cells, limit, budget)
  return search(cells, limit or 2, budget or 200000, nil)
end

function M.solve(cells, budget)
  local n, sol, nodes, aborted = search(cells, 1, budget or 200000, nil)
  if n >= 1 then return sol, nodes end
  return nil, aborted and "budget" or "no solution"
end

-- Logical solver with naked and hidden singles only. Returns solved (bool),
-- the grid reached, and the counts of naked / hidden placements.
function M.solve_singles(cells_in)
  local cells = copy(cells_in)
  local rows, cols, boxes = masks(cells)
  if not rows then return false, cells, 0, 0 end
  local naked, hidden = 0, 0
  local function place(i, d)
    local bit = 1 << (d - 1)
    cells[i] = d
    rows[ROW[i]] = rows[ROW[i]] | bit
    cols[COL[i]] = cols[COL[i]] | bit
    boxes[BOX[i]] = boxes[BOX[i]] | bit
  end
  while true do
    local progress, empty = false, 0
    for i = 1, 81 do
      if cells[i] == 0 then
        local m = ~(rows[ROW[i]] | cols[COL[i]] | boxes[BOX[i]]) & 0x1FF
        local n = POP[m]
        if n == 0 then return false, cells, naked, hidden end
        if n == 1 then
          place(i, DIGIT[m])
          naked = naked + 1
          progress = true
        else
          empty = empty + 1
        end
      end
    end
    if empty == 0 and not progress then return true, cells, naked, hidden end
    if not progress then
      for u = 1, 27 do
        local unit = UNITS[u]
        for d = 1, 9 do
          local bit = 1 << (d - 1)
          local where, cnt, placed = 0, 0, false
          for k = 1, 9 do
            local i = unit[k]
            local v = cells[i]
            if v == d then
              placed = true
              break
            end
            if v == 0 and (~(rows[ROW[i]] | cols[COL[i]] | boxes[BOX[i]]) & bit) ~= 0 then
              cnt = cnt + 1
              where = i
            end
          end
          if not placed then
            if cnt == 0 then return false, cells, naked, hidden end
            if cnt == 1 then
              place(where, d)
              hidden = hidden + 1
              progress = true
            end
          end
        end
        if progress then break end
      end
      if not progress then
        local left = 0
        for i = 1, 81 do if cells[i] == 0 then left = left + 1 end end
        return left == 0, cells, naked, hidden
      end
    end
  end
end

function M.clues(cells)
  local n = 0
  for i = 1, 81 do if cells[i] ~= 0 then n = n + 1 end end
  return n
end

-- Grade of a puzzle that has a unique solution.
function M.grade(cells)
  local ok = M.solve_singles(cells)
  local clues = M.clues(cells)
  if not ok then return "hard", clues end
  if clues >= M.LEVELS.easy.min_clues then return "easy", clues end
  return "medium", clues
end

-- A random complete grid: three independent diagonal boxes, then a
-- randomized search fills the rest (always succeeds).
function M.random_solution(rng)
  local cells = {}
  for i = 1, 81 do cells[i] = 0 end
  for b = 0, 2 do
    local digits = {1, 2, 3, 4, 5, 6, 7, 8, 9}
    rng:shuffle(digits, 9)
    local k = 0
    for dr = 0, 2 do
      for dc = 0, 2 do
        k = k + 1
        cells[(b * 3 + dr) * 9 + b * 3 + dc + 1] = digits[k]
      end
    end
  end
  local n, sol, nodes = search(cells, 1, 1000000, rng)
  if n ~= 1 then error("sudoku: random fill failed") end
  return sol, nodes
end

local Gen = {}
Gen.__index = Gen

-- opts: attempts (fresh solutions tried for "hard", default 4),
--       budget (nodes per uniqueness check, default 20000)
function M.generator(rng, level, opts)
  local spec = M.LEVELS[level]
  if not spec then error("sudoku: unknown level " .. tostring(level), 2) end
  opts = opts or {}
  local self = setmetatable({
    rng = rng, level = level, spec = spec,
    attempts = opts.attempts or 4, budget = opts.budget or 20000,
    nodes = 0, steps = 0, round = 0, done = false, result = nil, best = nil,
  }, Gen)
  self:_new_round()
  return self
end

function Gen:_new_round()
  self.round = self.round + 1
  local sol, nodes = M.random_solution(self.rng)
  self.nodes = self.nodes + nodes
  self.solution = sol
  self.puzzle = copy(sol)
  -- dig order: cells paired with their 180-degree partner (symmetric puzzles)
  local order, k = {}, 0
  for i = 1, 41 do
    k = k + 1
    order[k] = i
  end
  self.rng:shuffle(order, k)
  self.order, self.pos = order, 0
  self.clues = 81
end

function Gen:_finish_round()
  local grade, clues = M.grade(self.puzzle)
  local r = {puzzle = copy(self.puzzle), solution = self.solution, level = self.level,
    clues = clues, grade = grade}
  local fits = grade == self.level
  -- Not the requested grade: keep the closest try (fewest clues) as fallback.
  if fits or not self.best or r.clues < self.best.clues then self.best = r end
  if fits or self.round >= self.attempts then
    self.best.nodes, self.best.steps, self.best.rounds = self.nodes, self.steps, self.round
    self.result, self.done = self.best, true
    return true
  end
  self:_new_round()
  return false
end

-- One dig attempt (at most one bounded uniqueness check). Returns done.
function Gen:step()
  if self.done then return true end
  self.steps = self.steps + 1
  local spec = self.spec
  if self.pos >= #self.order or self.clues <= spec.target then
    return self:_finish_round()
  end
  self.pos = self.pos + 1
  local i = self.order[self.pos]
  local j = 82 - i
  local p = self.puzzle
  local vi, vj = p[i], p[j]
  local removed = (i == j) and 1 or 2
  if self.clues - removed < spec.min_clues then return false end
  p[i], p[j] = 0, 0
  local keep
  if spec.singles then
    keep = M.solve_singles(p)
  else
    local n, _, nodes, aborted = search(p, 2, self.budget, nil)
    self.nodes = self.nodes + nodes
    keep = (n == 1 and not aborted)
  end
  if keep then
    self.clues = self.clues - removed
  else
    p[i], p[j] = vi, vj
  end
  return false
end

function M.generate(rng, level, opts)
  local g = M.generator(rng, level, opts)
  while not g:step() do end
  return g.result
end

-- ------------------------------------------------------------ UI helpers --

-- Candidate mask of an empty cell given the current entries.
function M.candidates(cells, i)
  local used = 0
  local r, c, b = ROW[i], COL[i], BOX[i]
  for j = 1, 81 do
    if j ~= i and (ROW[j] == r or COL[j] == c or BOX[j] == b) then
      local v = cells[j]
      if v ~= 0 then used = used | (1 << (v - 1)) end
    end
  end
  return ~used & 0x1FF
end

function M.digits_of(mask)
  local t = {}
  for d = 1, 9 do if mask & (1 << (d - 1)) ~= 0 then t[#t + 1] = d end end
  return t
end

-- Set of cells (index -> true) whose digit repeats in a row, column or box.
function M.conflicts(cells)
  local bad = {}
  for u = 1, 27 do
    local unit, first = UNITS[u], {}
    for k = 1, 9 do
      local i = unit[k]
      local v = cells[i]
      if v ~= 0 then
        local f = first[v]
        if f then
          bad[f] = true
          bad[i] = true
        else
          first[v] = i
        end
      end
    end
  end
  return bad
end

function M.is_solved(cells)
  for i = 1, 81 do if cells[i] == 0 then return false end end
  return next(M.conflicts(cells)) == nil
end

function M.units() return UNITS end

function M.encode(cells)
  local t = {}
  for i = 1, 81 do t[i] = cells[i] end
  return table.concat(t)
end

function M.decode(s)
  if type(s) ~= "string" then return nil end
  s = s:gsub("%.", "0")
  if #s ~= 81 or s:find("[^0-9]") then return nil end
  local cells = {}
  for i = 1, 81 do cells[i] = s:byte(i) - 48 end
  return cells
end

-- Pencil marks: 81 masks <-> 243 hex digits.
function M.encode_notes(notes)
  local t = {}
  for i = 1, 81 do t[i] = string.format("%03x", notes[i] or 0) end
  return table.concat(t)
end

function M.decode_notes(s)
  if type(s) ~= "string" or #s ~= 243 or s:find("[^0-9a-f]") then return nil end
  local n = {}
  for i = 1, 81 do
    n[i] = tonumber(s:sub(i * 3 - 2, i * 3), 16) & 0x1FF
  end
  return n
end

return M
