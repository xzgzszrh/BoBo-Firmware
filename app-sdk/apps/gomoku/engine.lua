-- gomoku/engine.lua -- free-style gomoku (five or more in a row wins) with a
-- light pattern-scoring AI for ESP32 (S5 M1). UI-independent single-file
-- module: no require, no globals, no io/os/load. Optional rng injection for
-- tie-breaking and the "easy" level.
--
-- AI = threat/pattern scoring of every empty cell within distance 2 of a
-- stone, for both colours (attack + 0.9 x defence), with combination bonuses
-- (four+three, double three). Two levels, "easy" and "normal" (the "hard"
-- 2-ply look-ahead was removed in 2.6 by user decision). Work is at most two
-- cell evaluations per candidate, so one AI move has a fixed worst case.

local M = {}

local EMPTY, BLACK, WHITE = 0, 1, 2
M.EMPTY, M.BLACK, M.WHITE = EMPTY, BLACK, WHITE

local FIVE, OPEN4, FOUR, OPEN3, THREE, OPEN2, TWO, ONE = 8, 7, 6, 5, 4, 3, 2, 1
M.SHAPES = {FIVE = FIVE, OPEN4 = OPEN4, FOUR = FOUR, OPEN3 = OPEN3, THREE = THREE,
  OPEN2 = OPEN2, TWO = TWO, ONE = ONE, NONE = 0}
local SCORE = {[0] = 0, [ONE] = 4, [TWO] = 20, [OPEN2] = 200, [THREE] = 500, [OPEN3] = 5000,
  [FOUR] = 10000, [OPEN4] = 100000, [FIVE] = 1000000}
M.SCORE = SCORE
local DX = {1, 0, 1, 1}
local DY = {0, 1, 1, -1}

function M.new(n)
  n = n or 15
  local g = {n = n, cells = {}, near = {}, moves = {}, turn = BLACK, winner = nil, count = 0}
  for i = 1, n * n do
    g.cells[i] = EMPTY
    g.near[i] = 0
  end
  return g
end

function M.idx(g, x, y) return y * g.n + x + 1 end
function M.xy(g, i) return (i - 1) % g.n, (i - 1) // g.n end

local function update_near(g, i, delta)
  local n = g.n
  local x, y = (i - 1) % n, (i - 1) // n
  for yy = math.max(0, y - 2), math.min(n - 1, y + 2) do
    for xx = math.max(0, x - 2), math.min(n - 1, x + 2) do
      local j = yy * n + xx + 1
      g.near[j] = g.near[j] + delta
    end
  end
end

-- Stones of `color` in a line through i (i itself counted as color).
local function line_len(g, i, k, color)
  local n, cells = g.n, g.cells
  local x, y = (i - 1) % n, (i - 1) // n
  local dx, dy = DX[k], DY[k]
  local len, a, b = 1, i, i
  local cx, cy = x + dx, y + dy
  while cx >= 0 and cx < n and cy >= 0 and cy < n and cells[cy * n + cx + 1] == color do
    len = len + 1
    b = cy * n + cx + 1
    cx, cy = cx + dx, cy + dy
  end
  cx, cy = x - dx, y - dy
  while cx >= 0 and cx < n and cy >= 0 and cy < n and cells[cy * n + cx + 1] == color do
    len = len + 1
    a = cy * n + cx + 1
    cx, cy = cx - dx, cy - dy
  end
  return len, a, b
end

-- Places a stone for the side to move. Returns true and, on a win, the two
-- ends of the winning line {a, b}; or false, reason.
function M.place(g, i)
  if g.winner then return false, "game over" end
  if math.type(i) ~= "integer" or i < 1 or i > g.n * g.n then return false, "off board" end
  if g.cells[i] ~= EMPTY then return false, "occupied" end
  local color = g.turn
  g.cells[i] = color
  g.count = g.count + 1
  g.moves[g.count] = i
  update_near(g, i, 1)
  local win = nil
  for k = 1, 4 do
    local len, a, b = line_len(g, i, k, color)
    if len >= 5 then
      win = {a, b}
      g.winner = color
      break
    end
  end
  if not win and g.count == g.n * g.n then g.winner = 0 end -- draw
  g.turn = 3 - color
  return true, win
end

function M.undo(g)
  if g.count == 0 then return false end
  local i = g.moves[g.count]
  g.moves[g.count] = nil
  g.count = g.count - 1
  g.turn = g.cells[i]
  g.cells[i] = EMPTY
  update_near(g, i, -1)
  g.winner = nil
  return true, i
end

-- Looks from the cell next to (x, y) in direction (dx, dy). Returns
-- run   stones of `color` right after the cell,
-- free  empty cells after the run (0, 1 or 2; 1 when stones follow a gap),
-- ext   stones of `color` right after exactly one empty cell,
-- extfree  whether the cell after those stones is empty.
local function scan(cells, n, x, y, dx, dy, color)
  local run = 0
  local cx, cy = x + dx, y + dy
  while cx >= 0 and cx < n and cy >= 0 and cy < n and cells[cy * n + cx + 1] == color do
    run = run + 1
    cx, cy = cx + dx, cy + dy
  end
  if cx < 0 or cx >= n or cy < 0 or cy >= n or cells[cy * n + cx + 1] ~= EMPTY then
    return run, 0, 0, false
  end
  local ex, ey = cx + dx, cy + dy
  local ext = 0
  while ex >= 0 and ex < n and ey >= 0 and ey < n and cells[ey * n + ex + 1] == color do
    ext = ext + 1
    ex, ey = ex + dx, ey + dy
  end
  local after_empty = ex >= 0 and ex < n and ey >= 0 and ey < n and cells[ey * n + ex + 1] == EMPTY
  if ext > 0 then return run, 1, ext, after_empty end
  return run, after_empty and 2 or 1, 0, false
end

-- Shape made by putting `color` on the empty cell (x, y), along direction k.
local function shape(cells, n, x, y, k, color)
  local dx, dy = DX[k], DY[k]
  local r1, f1, e1, ef1 = scan(cells, n, x, y, dx, dy, color)
  local r2, f2, e2, ef2 = scan(cells, n, x, y, -dx, -dy, color)
  local total = 1 + r1 + r2
  if total >= 5 then return FIVE end
  if total == 4 then
    if f1 > 0 and f2 > 0 then return OPEN4 end
    if f1 > 0 or f2 > 0 then return FOUR end
    return 0
  end
  if (e1 > 0 and total + e1 >= 4) or (e2 > 0 and total + e2 >= 4) then return FOUR end
  if total == 3 then
    if f1 > 0 and f2 > 0 and f1 + f2 >= 3 then return OPEN3 end
    if f1 + f2 >= 2 then return THREE end
    return 0
  end
  if e1 > 0 and total + e1 == 3 then return (f2 > 0 and ef1) and OPEN3 or THREE end
  if e2 > 0 and total + e2 == 3 then return (f1 > 0 and ef2) and OPEN3 or THREE end
  if total == 2 then
    if f1 > 0 and f2 > 0 and f1 + f2 >= 3 then return OPEN2 end
    if f1 + f2 >= 2 then return TWO end
    return 0
  end
  if (e1 > 0 and f2 > 0 and ef1) or (e2 > 0 and f1 > 0 and ef2) then return OPEN2 end
  if e1 > 0 or e2 > 0 then return TWO end
  if f1 > 0 and f2 > 0 and f1 + f2 >= 3 then return ONE end
  return 0
end
M._shape = function(g, i, k, color)
  local x, y = (i - 1) % g.n, (i - 1) // g.n
  return shape(g.cells, g.n, x, y, k, color)
end

-- Value of playing `color` on empty cell i.
local function value(g, i, color)
  local n, cells = g.n, g.cells
  local x, y = (i - 1) % n, (i - 1) // n
  local s, fours, threes = 0, 0, 0
  for k = 1, 4 do
    local sh = shape(cells, n, x, y, k, color)
    s = s + SCORE[sh]
    if sh == FOUR or sh == OPEN4 then
      fours = fours + 1
    elseif sh == OPEN3 then
      threes = threes + 1
    end
  end
  if fours >= 2 or (fours >= 1 and threes >= 1) then
    if s < 50000 then s = 50000 end
  elseif threes >= 2 then
    if s < 20000 then s = 20000 end
  end
  return s
end
M.value = value

local function candidates(g)
  local list, k = {}, 0
  local cells, near = g.cells, g.near
  for i = 1, g.n * g.n do
    if cells[i] == EMPTY and near[i] > 0 then
      k = k + 1
      list[k] = i
    end
  end
  return list, k
end

local function center_bonus(g, i)
  local n = g.n
  local c = (n - 1) // 2
  local x, y = (i - 1) % n, (i - 1) // n
  local d = math.max(math.abs(x - c), math.abs(y - c))
  return c - d
end

-- Chooses a move for the side to move. opts: level "easy"|"normal" (any other
-- value, including the removed "hard", plays "normal"), rng (tie-breaks, easy
-- randomness). At most 2 evaluations per candidate cell.
-- Returns index, info {evals, reason, score}.
function M.ai_move(g, opts)
  opts = opts or {}
  local level, rng = opts.level or "normal", opts.rng
  local me = g.turn
  local opp = 3 - me
  if g.winner then return nil, {evals = 0, reason = "game over"} end
  local n = g.n
  if g.count == 0 then
    local c = (n - 1) // 2
    return c * n + c + 1, {evals = 0, reason = "opening"}
  end
  local list, k = candidates(g)
  local evals = 0
  local scored, ns = {}, 0
  local block = nil
  local def_w = level == "easy" and 6 or 9
  for t = 1, k do
    local i = list[t]
    local a = value(g, i, me)
    local d = value(g, i, opp)
    evals = evals + 2
    if a >= SCORE[FIVE] then return i, {evals = evals, reason = "win", score = a} end
    if d >= SCORE[FIVE] and not block then block = i end
    ns = ns + 1
    scored[ns] = {i = i, s = a * 10 + d * def_w + center_bonus(g, i)}
  end
  if block then return block, {evals = evals, reason = "block five"} end
  table.sort(scored, function(p, q)
    if p.s ~= q.s then return p.s > q.s end
    return p.i < q.i
  end)
  if ns == 0 then return nil, {evals = evals, reason = "no move"} end
  local top = scored[1]
  -- tie-break among equal best scores with the rng (deterministic per seed)
  if rng then
    local ties = 1
    while ties < ns and scored[ties + 1].s == top.s do ties = ties + 1 end
    top = scored[rng:int(1, ties)]
  end
  if level == "easy" and rng then
    -- sometimes take the 2nd or 3rd best move (never ignore a forced block)
    if top.s < SCORE[OPEN4] * 9 and rng:chance(0.35) then
      top = scored[math.min(ns, rng:int(1, 3))]
    end
    return top.i, {evals = evals, reason = "easy", score = top.s}
  end
  return top.i, {evals = evals, reason = "greedy", score = top.s}
end

-- Save: "gmv1;n;<moves as 2 base-36 chars>" (225 moves -> 450 chars).
local B36 = "0123456789abcdefghijklmnopqrstuvwxyz"
function M.encode(g)
  local t = {}
  for k = 1, g.count do
    local v = g.moves[k] - 1
    local hi, lo = v // 36 + 1, v % 36 + 1
    t[k] = B36:sub(hi, hi) .. B36:sub(lo, lo)
  end
  return string.format("gmv1;%d;%s", g.n, table.concat(t))
end

function M.decode(s)
  if type(s) ~= "string" then return nil, "bad save" end
  local n, mv = s:match("^gmv1;(%d+);([0-9a-z]*)$")
  n = tonumber(n)
  if not n or n < 5 or n > 19 or #mv % 2 ~= 0 then return nil, "bad save" end
  local g = M.new(n)
  for k = 1, #mv, 2 do
    local hi = B36:find(mv:sub(k, k), 1, true) - 1
    local lo = B36:find(mv:sub(k + 1, k + 1), 1, true) - 1
    local ok = M.place(g, hi * 36 + lo + 1)
    if not ok then return nil, "bad move" end
  end
  return g
end

return M
