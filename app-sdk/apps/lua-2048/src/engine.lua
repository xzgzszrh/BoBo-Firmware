-- game-2048/engine.lua -- 2048 rules, UI-independent (S5 M1).
--
-- Single-file module (no require, no globals, no io/os/load). Randomness comes
-- from an injected rng object with rng:int(lo, hi) (luakit/rng.lua).
--
-- Board: g.cells[1..n*n], row-major from the top-left, 0 = empty, otherwise
-- the tile value (2, 4, 8, ...). M.move() returns the indices whose value
-- changed so the UI can repaint (and partially refresh) only those tiles.

local M = {}

M.WIN = 2048
M.DIRS = {left = true, right = true, up = true, down = true}

function M.new(n)
  n = n or 4
  local cells = {}
  for i = 1, n * n do cells[i] = 0 end
  return {n = n, cells = cells, score = 0, best = 0, moves = 0, won = false, over = false}
end

-- Puts a 2 (90 %) or a 4 (10 %) on a random empty cell. Returns index, value
-- or nil when the board is full.
function M.spawn(g, rng)
  local cells = g.cells
  local empties, k = {}, 0
  for i = 1, #cells do
    if cells[i] == 0 then
      k = k + 1
      empties[k] = i
    end
  end
  if k == 0 then return nil end
  local idx = empties[rng:int(1, k)]
  local v = rng:int(1, 10) == 1 and 4 or 2
  cells[idx] = v
  return idx, v
end

function M.start(rng, n, best)
  local g = M.new(n)
  g.best = best or 0
  M.spawn(g, rng)
  M.spawn(g, rng)
  return g
end

-- Slides one line toward its first element. Each tile merges at most once
-- per move ([2,2,2,2] -> [4,4,0,0], [2,2,4,0] -> [4,4,0,0]).
-- Returns a new line, the score gained and whether anything moved.
function M.slide_line(line, n)
  n = n or #line
  local out, gained, k, pending = {}, 0, 0, 0
  for i = 1, n do
    local v = line[i]
    if v ~= 0 then
      if pending == v then
        k = k + 1
        out[k] = v * 2
        gained = gained + v * 2
        pending = 0
      else
        if pending ~= 0 then
          k = k + 1
          out[k] = pending
        end
        pending = v
      end
    end
  end
  if pending ~= 0 then
    k = k + 1
    out[k] = pending
  end
  for i = k + 1, n do out[i] = 0 end
  local moved = false
  for i = 1, n do
    if out[i] ~= line[i] then
      moved = true
      break
    end
  end
  return out, gained, moved
end

-- Cell index of position i (1 = the edge tiles move toward) on row/column k.
local function line_index(n, dir, k, i)
  if dir == "left" then return (k - 1) * n + i end
  if dir == "right" then return (k - 1) * n + (n - i + 1) end
  if dir == "up" then return (i - 1) * n + k end
  return (n - i) * n + k -- down
end

function M.can_move(g)
  local n, c = g.n, g.cells
  for r = 0, n - 1 do
    for col = 1, n do
      local i = r * n + col
      local v = c[i]
      if v == 0 then return true end
      if col < n and c[i + 1] == v then return true end
      if r < n - 1 and c[i + n] == v then return true end
    end
  end
  return false
end

function M.max_tile(g)
  local m = 0
  for i = 1, #g.cells do
    if g.cells[i] > m then m = g.cells[i] end
  end
  return m
end

-- Applies a move. Returns false when nothing moves (no tile spawns), else
-- true and {changed = {cell indices}, gained = n, spawned = index|nil,
-- just_won = bool}. `changed` lists, once each and in index order, exactly
-- the cells whose value differs from before the move (spawn included), so
-- the UI repaints only those tiles.
function M.move(g, dir, rng)
  if not M.DIRS[dir] then error("2048: bad direction " .. tostring(dir), 2) end
  if g.over then return false end
  local n, cells = g.n, g.cells
  local before = {}
  for i = 1, n * n do before[i] = cells[i] end
  local gained_total, moved_any = 0, false
  local line, idx = {}, {}
  for k = 1, n do
    for i = 1, n do
      idx[i] = line_index(n, dir, k, i)
      line[i] = cells[idx[i]]
    end
    local out, gained, moved = M.slide_line(line, n)
    if moved then
      moved_any = true
      gained_total = gained_total + gained
      for i = 1, n do cells[idx[i]] = out[i] end
    end
  end
  if not moved_any then return false end
  g.score = g.score + gained_total
  if g.score > g.best then g.best = g.score end
  g.moves = g.moves + 1
  local spawned = M.spawn(g, rng)
  local changed = {}
  for i = 1, n * n do
    if cells[i] ~= before[i] then changed[#changed + 1] = i end
  end
  local just_won = false
  if not g.won and M.max_tile(g) >= M.WIN then
    g.won = true
    just_won = true
  end
  g.over = not M.can_move(g)
  return true, {changed = changed, gained = gained_total, spawned = spawned, just_won = just_won}
end

-- Save format (fits one app.<id> value, <= 2048 B):
-- "2048v1;n;score;best;moves;won;c1,c2,...". About 60-110 bytes for 4x4.
function M.encode(g)
  return string.format("2048v1;%d;%d;%d;%d;%d;%s", g.n, g.score, g.best, g.moves,
    g.won and 1 or 0, table.concat(g.cells, ","))
end

local function is_tile(v)
  if v == 0 then return true end
  if v < 2 or v > (1 << 20) then return false end
  return v & (v - 1) == 0
end

function M.decode(s)
  if type(s) ~= "string" or #s > 2048 then return nil, "bad save" end
  local n, score, best, moves, won, list = s:match("^2048v1;(%d+);(%d+);(%d+);(%d+);([01]);([%d,]+)$")
  if not n then return nil, "bad save" end
  n = math.tointeger(tonumber(n))
  if not n or n < 3 or n > 6 then return nil, "bad size" end
  local g = M.new(n)
  local i = 0
  for v in list:gmatch("%d+") do
    i = i + 1
    local x = math.tointeger(tonumber(v))
    if i > n * n or not x or not is_tile(x) then return nil, "bad cells" end
    g.cells[i] = x
  end
  if i ~= n * n then return nil, "bad cells" end
  g.score = math.tointeger(tonumber(score))
  g.best = math.tointeger(tonumber(best))
  g.moves = math.tointeger(tonumber(moves))
  g.won = won == "1"
  if g.best < g.score then g.best = g.score end
  g.over = not M.can_move(g)
  return g
end

return M
