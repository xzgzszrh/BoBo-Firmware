-- ==== 模块 rng_mod ====
local rng_mod = (function()
-- luakit/rng.lua -- seedable, deterministic PRNG for BoBo Lua apps (S5).
--
-- xoshiro256** seeded through splitmix64. Pure Lua 5.4/5.5: relies on 64-bit
-- integers with wrap-around arithmetic (the Lua default, and the BoBo luaconf
-- "int64 + double"). Not a cryptographic generator.
--
-- Single-file module: returns a table, creates no globals, needs no require,
-- io, os, load or math.random. Apps receive an rng object by injection, so
-- every engine is deterministic under test and never touches the global
-- math.random state.
--
--   local R = <this module>
--   local rng = R.new(seed)          -- seed: integer or string
--   rng:int(lo, hi)                  -- uniform integer in [lo, hi] (unbiased)
--   rng:int(n)                       -- uniform integer in [1, n]
--   rng:float()                      -- [0, 1)
--   rng:chance(p)                    -- true with probability p
--   rng:shuffle(t [, n])             -- Fisher-Yates, in place
--   rng:pick(t)                      -- a random element of t
--   rng:save() / R.restore(s)        -- 64-char hex state for save files

local M = {}
local Rng = {}
Rng.__index = Rng

local MAXI = math.maxinteger

local function rotl(x, k)
  return (x << k) | (x >> (64 - k))
end

-- One splitmix64 step: new state, output.
local function splitmix(s)
  s = s + 0x9E3779B97F4A7C15
  local z = s
  z = (z ~ (z >> 30)) * 0xBF58476D1CE4E5B9
  z = (z ~ (z >> 27)) * 0x94D049BB133111EB
  return s, z ~ (z >> 31)
end

local function seed_int(seed)
  local t = math.type(seed)
  if t == "integer" then return seed end
  if t == "float" then
    local i = math.tointeger(seed)
    if i then return i end
    return (string.unpack("<i8", string.pack("<d", seed)))
  end
  if type(seed) == "string" then
    local h = 0xcbf29ce484222325 -- FNV-1a 64
    for i = 1, #seed do
      h = (h ~ string.byte(seed, i)) * 0x100000001B3
    end
    return h
  end
  error("rng: seed must be an integer or a string", 3)
end

function M.new(seed)
  local s = seed_int(seed == nil and 0 or seed)
  local a, b, c, d
  s, a = splitmix(s)
  s, b = splitmix(s)
  s, c = splitmix(s)
  s, d = splitmix(s)
  if a == 0 and b == 0 and c == 0 and d == 0 then a = 1 end
  return setmetatable({a, b, c, d}, Rng)
end

-- Next raw 64-bit integer (any sign).
function Rng:next()
  local s0, s1, s2, s3 = self[1], self[2], self[3], self[4]
  local result = rotl(s1 * 5, 7) * 9
  local t = s1 << 17
  s2 = s2 ~ s0
  s3 = s3 ~ s1
  s1 = s1 ~ s2
  s0 = s0 ~ s3
  s2 = s2 ~ t
  s3 = rotl(s3, 45)
  self[1], self[2], self[3], self[4] = s0, s1, s2, s3
  return result
end

function Rng:int(lo, hi)
  if hi == nil then lo, hi = 1, lo end
  if math.type(lo) ~= "integer" or math.type(hi) ~= "integer" or lo > hi then
    error("rng:int needs integers lo <= hi", 2)
  end
  local n = hi - lo + 1
  if n <= 0 then error("rng:int range too large", 2) end
  local rem = (MAXI % n + 1) % n -- 2^63 mod n
  local limit = MAXI - rem
  while true do
    local r = self:next() >> 1 -- 0 .. 2^63-1
    if r <= limit then return lo + r % n end
  end
end

function Rng:float()
  return (self:next() >> 11) * (1.0 / 9007199254740992.0)
end

function Rng:chance(p)
  return self:float() < p
end

function Rng:shuffle(t, n)
  n = n or #t
  for i = n, 2, -1 do
    local j = self:int(1, i)
    t[i], t[j] = t[j], t[i]
  end
  return t
end

function Rng:pick(t)
  local n = #t
  if n == 0 then return nil end
  return t[self:int(1, n)]
end

function Rng:save()
  return string.format("%016x%016x%016x%016x", self[1], self[2], self[3], self[4])
end

function M.restore(s)
  if type(s) ~= "string" or #s ~= 64 or s:find("[^0-9a-fA-F]") then return nil, "bad rng state" end
  local v = {}
  for i = 1, 4 do
    v[i] = tonumber("0x" .. s:sub(i * 16 - 15, i * 16))
    if math.type(v[i]) ~= "integer" then return nil, "bad rng state" end
  end
  if v[1] == 0 and v[2] == 0 and v[3] == 0 and v[4] == 0 then return nil, "bad rng state" end
  return setmetatable(v, Rng)
end

M.Rng = Rng
return M
end)()

-- ==== 模块 engine ====
local engine = (function()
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
end)()

-- ==== 界面（K = kit）====
-- ink-sudoku: 数独 (engine: apps/sudoku/engine.lua — unique solutions, graded levels, notes).
-- Pages: home (continue / new / level / records / help) -> making (generator in timer slices) -> game.
-- Game: tap a cell, then a digit. Keys: up / down walk the empty cells, long down opens the digit row
-- (up / down pick, long down enters), long up closes it.
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

local LEVELS = {{"easy", "入门"}, {"medium", "进阶"}, {"hard", "高手"}}
local st = {level = 1, rec = {}}  -- rec[level] = {wins=, ms=}
local g, rng, last, gen, mode
local Game, Home, Making = {}, {}, {}
local grid, status, pad = nil, nil, {}

-- A game is five values (each under the 2048-byte limit): grids as 81 digits, notes as 243 hex digits.
local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then
    local u = {}
    for k, x in ipairs(g.undo) do u[k] = x[1] .. "," .. x[2] .. "," .. x[3] end
    bobo.state.set("gp", E.encode(g.puzzle))
    bobo.state.set("gs", E.encode(g.solution))
    bobo.state.set("gc", E.encode(g.cells))
    bobo.state.set("gn", E.encode_notes(g.notes))
    K.save("g", {level = g.level, ms = g.ms, hints = g.hints, sel = g.sel, pen = g.pen, undo = table.concat(u, ";")})
  else
    bobo.state.delete("g")
  end
end

local function load()
  local m = K.load("g")
  if not m then return nil end
  m.puzzle, m.solution = E.decode(bobo.state.get("gp")), E.decode(bobo.state.get("gs"))
  m.cells, m.notes = E.decode(bobo.state.get("gc")), E.decode_notes(bobo.state.get("gn"))
  local u = {}
  for i, v, n in m.undo:gmatch("(%d+),(%d+),(%d+)") do u[#u + 1] = {tonumber(i), tonumber(v), tonumber(n)} end
  m.undo = u
  return m
end

local function count_empty()
  local k = 0
  for i = 1, 81 do if g.cells[i] == 0 then k = k + 1 end end
  return k
end

local function peers(i)
  local t = {}
  for _, u in ipairs(E.units()) do
    for _, j in ipairs(u) do
      if j == i then
        for _, k in ipairs(u) do t[#t + 1] = k end
        break
      end
    end
  end
  return t
end

local function tick()
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 60000)
  last = now
end

local function geo()
  local top = K.top + K.lh.title + px(16)
  local bottom = K.bottom - 3 * K.btn_h - 2 * K.gap - px(16)
  local cell = math.min(K.cw, bottom - top) // 9
  local side = cell * 9
  return K.x0 + (K.w - side) // 2, top + (bottom - top - side) // 2, cell, side
end

local function paint_grid(it)
  local x0, y0, cell = it.x, it.y, it.cell
  local bad = E.conflicts(g.cells)
  for i = 1, 81 do
    local r, col = (i - 1) // 9, (i - 1) % 9
    local x, y = x0 + col * cell, y0 + r * cell
    local v, on = g.cells[i], g.sel == i
    if on then c.fill(x + 2, y + 2, cell - 3, cell - 3, "black") end
    local ink = on and "white" or "black"
    if v ~= 0 then
      local given = g.puzzle[i] ~= 0
      local font = given and "digits" or "title"
      c.text(x, y + (cell - K.lh[font]) // 2, tostring(v), {font = font, bold = not given, w = cell, align = "center", ink = ink})
      if bad[i] then c.fill(x + cell - px(12), y + px(4), px(8), px(8), ink) end
    elseif g.notes[i] ~= 0 then
      local s = cell // 3
      for _, d in ipairs(E.digits_of(g.notes[i])) do
        local nx, ny = x + ((d - 1) % 3) * s, y + ((d - 1) // 3) * s
        c.text(nx, ny + (s - K.lh.small) // 2, tostring(d), {font = "small", w = s, align = "center", ink = ink})
      end
    end
  end
  for k = 0, 9 do
    local w = k % 3 == 0 and px(3) or 1
    c.fill(x0 + k * cell - w // 2, y0, w, cell * 9 + 1, "black")
    c.fill(x0, y0 + k * cell - w // 2, cell * 9 + 1, w, "black")
  end
end

local function paint_status(it)
  local text = LEVELS[g.level][2] .. " · 还剩 " .. count_empty() .. " 格" .. (g.hints > 0 and (" · 提示 " .. g.hints) or "")
  if g.pen then text = text .. " · 笔记" end
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, text, {font = "title", w = it.w, align = "center"})
end

local function solved()
  g.done = true
  local r = st.rec[g.level] or {wins = 0, ms = g.ms}
  local fast = r.wins == 0 or g.ms < r.ms
  r.wins, r.ms = r.wins + 1, math.min(r.ms, g.ms)
  st.rec[g.level] = r
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "完成！", cancel = leave,
           text = LEVELS[g.level][2] .. "，用时 " .. K.clock(g.ms // 1000) .. (fast and "，最快记录！" or "") ..
                  (g.hints > 0 and ("（提示 " .. g.hints .. " 次）") or ""),
           buttons = {{text = "返回", on = leave}, {text = "下一题", primary = true, on = function() return Home.new() end}}}
end

local function set(i, v, note)
  if g.puzzle[i] ~= 0 then return end
  tick()
  g.undo[#g.undo + 1] = {i, g.cells[i], g.notes[i]}
  if #g.undo > 40 then table.remove(g.undo, 1) end
  if note then
    g.notes[i] = v == 0 and 0 or g.notes[i] ~ (1 << (v - 1))
  else
    g.cells[i] = v
    if v ~= 0 then
      g.notes[i] = 0
      -- The digit leaves the notes of its row, column and box.
      local bit = ~(1 << (v - 1))
      for _, j in ipairs(peers(i)) do g.notes[j] = g.notes[j] & bit end
    end
  end
  K.repaint({grid, status})
  if count_empty() == 0 and E.is_solved(g.cells) then return solved() end
  save()
end

-- Next / previous cell that is not a given, from the selection.
local function walk(d)
  local i = g.sel or (d > 0 and 0 or 82)
  for _ = 1, 81 do
    i = (i - 1 + d) % 81 + 1
    if g.puzzle[i] == 0 and g.cells[i] == 0 then g.sel = i; return end
  end
end

Game.title = "数独"
Game.draw = function()
  local x0, y0, cell, side = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(6), paint = paint_status}
  grid = K.add{id = "grid", x = x0, y = y0, w = side + 1, h = side + 1, cell = cell, paint = paint_grid}
  -- Three rows of finger-sized keys: 1-5, 6-9 + clear, tools.
  local y = K.bottom - 3 * K.btn_h - 2 * K.gap
  local rows = {{}, {}}
  for d = 1, 9 do
    local row = rows[d <= 5 and 1 or 2]
    row[#row + 1] = {id = "digit", idx = d, text = tostring(d), font = "title", on = function()
      if g.sel then set(g.sel, d, g.pen) end
      if mode == "pad" then mode = nil; K.set_focus(nil); K.repaint(pad) end
    end}
  end
  rows[2][5] = {id = "erase", text = "清除", on = function() if g.sel then set(g.sel, 0) end end}
  pad = K.buttons(K.cx, y, K.cw, K.btn_h, rows[1])
  for _, b in ipairs(K.buttons(K.cx, y + K.btn_h + K.gap, K.cw, K.btn_h, rows[2])) do pad[#pad + 1] = b end
  K.buttons(K.cx, y + 2 * (K.btn_h + K.gap), K.cw, K.btn_h, {
    {id = "pen", text = "笔记", sel = g.pen, on = function() g.pen = not g.pen; save(); K.render() end},
    {id = "undo", text = "撤销", on = function()
      local u = table.remove(g.undo)
      if u then g.cells[u[1]], g.notes[u[1]], g.sel = u[2], u[3], u[1]; save(); K.repaint({grid, status}) end
    end},
    {id = "hint", text = "提示", on = function()
      -- The selected cell if it is empty or wrong, else the next such cell.
      local s = g.sel or 1
      for k = 0, 80 do
        local i = (s - 1 + k) % 81 + 1
        if g.cells[i] ~= g.solution[i] then
          g.sel, g.hints = i, g.hints + 1
          return set(i, g.solution[i])
        end
      end
    end},
  })
end
Game.key = function(_, e)
  if mode == "pad" then
    if e.long and e.key == "up" then mode = nil; K.set_focus(nil); K.repaint(pad); return true end
    return false
  end
  if e.long then
    if e.key == "down" and g.sel then
      mode = "pad"
      K.set_focus(pad[1].n)
      K.repaint(pad)
      return true
    end
    return false
  end
  walk(e.key == "up" and -1 or 1)
  K.repaint({grid})
  return true
end

local function grid_tap(it, x, y)
  local col, r = (x - it.x) // it.cell, (y - it.y) // it.cell
  if col < 0 or col > 8 or r < 0 or r > 8 then return end
  g.sel = r * 9 + col + 1
  K.repaint({grid})
end

Making.title = "数独"
Making.draw = function()
  c.text(K.cx, K.top + px(120), "正在出题……", {font = "title", bold = true, w = K.cw, align = "center"})
  c.text(K.cx, K.top + px(170), LEVELS[st.level][2] .. "：每题只有一个解", {font = "body", ink = "dark", w = K.cw, align = "center"})
end

local function step()
  if K.page() ~= Making then gen = nil; return end
  while not gen:step() do
    -- About a fifth of the 5 M instruction budget per slice, then yield to input and refresh.
    if bobo.budget().used > 1000000 then K.after(0, step); return end
  end
  local r = gen.result
  gen = nil
  g = {level = st.level, puzzle = r.puzzle, solution = r.solution, cells = {}, notes = {}, undo = {}, ms = 0, hints = 0}
  for i = 1, 81 do g.cells[i], g.notes[i] = r.puzzle[i], 0 end
  last, mode = bobo.time.ms(), nil
  bobo.log("puzzle " .. r.level .. " clues " .. r.clues .. " steps " .. r.steps)
  save()
  K.replace(Game)
end

function Home.new()
  gen = E.generator(rng, LEVELS[st.level][1])
  if K.page() == Home then K.go(Making) else K.replace(Making) end
  K.after(0, step)
  return true
end

local function help()
  return K.help("规则", {
    "在空格里填 1 到 9，让每一行、每一列和每个 3×3 小方块里 1 到 9 都只出现一次。每题都只有一个解。",
    "点一个空格，再点下面的数字。打开“笔记”后点数字是记下候选数，再点一次去掉。填对的数会自动从同行、同列、同块的笔记里划掉。",
    "右上角有小黑块的数和别的数重复了。“提示”会把选中的格子填对；它已经对了就找下一个空格或错格。",
    "按键：上 / 下键在空格之间移动；长按下键打开数字行，上 / 下选数，长按下键填入；长按上键收起数字行。",
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for i, l in ipairs(LEVELS) do
      local r = st.rec[i]
      rows[i] = {text = l[2], sub = r and ("完成 " .. r.wins .. " 题") or "还没有完成",
                 detail = r and ("最快 " .. K.clock(r.ms // 1000)) or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

-- Home card: the puzzle in progress (or a sample) and the fastest time of each level.
local SAMPLE = "530070000600195000098000060800060003400803001700020006060000280000419005000080079"
local function home_card(x, y, w, h)
  local live = g and not g.done
  local stats = {}
  for i, l in ipairs(LEVELS) do
    local r = st.rec[i]
    stats[i] = {r and K.clock(r.ms // 1000) or "--:--", l[2] .. " 最快"}
  end
  K.card(x, y, w, h, function(bx, by, bw, bh)
    local cell = math.min(bw, bh) // 9
    local side = cell * 9
    local x0, y0 = bx + (bw - side) // 2, by + (bh - side) // 2
    local font = (K.lh.body <= cell - 2 and "body") or (K.lh.small <= cell and "small") or nil
    for i = 1, 81 do
      local v, given
      if live then v, given = g.cells[i], g.puzzle[i] ~= 0 else v, given = tonumber(SAMPLE:sub(i, i)), true end
      if v ~= 0 then
        local cx, cy = x0 + ((i - 1) % 9) * cell, y0 + ((i - 1) // 9) * cell
        if not given then c.fill(cx + 2, cy + 2, cell - 3, cell - 3, "light") end
        if font then
          c.text(cx, cy + (cell - K.lh[font]) // 2, tostring(v), {font = font, bold = not given, w = cell, align = "center"})
        else
          local d = math.max(2, cell // 3)
          c.fill(cx + (cell - d) // 2, cy + (cell - d) // 2, d, d, "black", d // 2)
        end
      end
    end
    for k = 0, 9 do
      local lw = k % 3 == 0 and math.max(2, px(2)) or 1
      c.fill(x0 + k * cell - lw // 2, y0, lw, side + 1, "black")
      c.fill(x0, y0 + k * cell - lw // 2, side + 1, lw, "black")
    end
  end, stats)
end

Home.title = "数独"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local labels = {}
  for i, l in ipairs(LEVELS) do labels[i] = l[2] end
  K.menu{
    cont = g and not g.done and ("继续  " .. LEVELS[g.level][2] .. " · 还剩 " .. count_empty() .. " 格"),
    on_cont = function() last = bobo.time.ms(); K.go(Game) end,
    new = "新题",
    on_new = Home.new,
    card = home_card,
    settings = {{label = "级别", labels = labels, sel = st.level, id = "level",
                 pick = function(i) st.level = i; save(); K.render() end}},
    rows = {{id = "records", text = "记录", on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    g = load()
    last = bobo.time.ms()
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = function(e)
    -- Taps on the grid arrive as actions on region "grid" with the touch point.
    if e.type == "action" and e.id == "grid" and not K.modal() then return grid_tap(grid, e.x, e.y) end
    K.event(e)
  end,
  stop = function()
    if g and not g.done then tick() end
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
