-- lights.lua: Lights Out on an n x n board (n = 3..6). Pressing a cell flips it and its four neighbours.
-- Boards are made by random presses from all-off, so every board is solvable; solve() finds a press set by
-- Gaussian elimination over GF(2) (bit rows), used for hints.
local M = {}

function M.neighbours(n, i)
  local r, c = (i - 1) // n, (i - 1) % n
  local t = {i}
  if r > 0 then t[#t + 1] = i - n end
  if r < n - 1 then t[#t + 1] = i + n end
  if c > 0 then t[#t + 1] = i - 1 end
  if c < n - 1 then t[#t + 1] = i + 1 end
  return t
end

-- Flips cell i and its neighbours; returns the changed cells.
function M.press(g, i)
  local t = M.neighbours(g.n, i)
  for _, j in ipairs(t) do g.on[j] = 1 - g.on[j] end
  return t
end

function M.lit(g)
  local k = 0
  for i = 1, g.n * g.n do k = k + g.on[i] end
  return k
end

function M.new(n, rng)
  local g = {n = n, on = {}, moves = 0, hints = 0, undo = {}}
  for i = 1, n * n do g.on[i] = 0 end
  while M.lit(g) == 0 do
    for i = 1, n * n do
      if rng:int(1, 2) == 1 then M.press(g, i) end
    end
  end
  return g
end

-- A set of presses that switches every light off (cells in index order), or nil when none exists.
function M.solve(g)
  local n2 = g.n * g.n
  local rows = {}
  for i = 1, n2 do
    local r = g.on[i] << n2
    for _, j in ipairs(M.neighbours(g.n, i)) do r = r | (1 << (j - 1)) end
    rows[i] = r
  end
  local pivots, row = {}, 1
  for col = 1, n2 do
    local bit = 1 << (col - 1)
    local p = nil
    for k = row, n2 do
      if rows[k] & bit ~= 0 then p = k; break end
    end
    if p then
      rows[row], rows[p] = rows[p], rows[row]
      for k = 1, n2 do
        if k ~= row and rows[k] & bit ~= 0 then rows[k] = rows[k] ~ rows[row] end
      end
      pivots[row] = col
      row = row + 1
    end
  end
  for k = row, n2 do
    if rows[k] >> n2 & 1 == 1 then return nil end
  end
  local out = {}
  for k = 1, row - 1 do
    if rows[k] >> n2 & 1 == 1 then out[#out + 1] = pivots[k] end
  end
  table.sort(out)
  return out
end

function M.play(g, i)
  local changed = M.press(g, i)
  g.moves = g.moves + 1
  g.undo[#g.undo + 1] = i
  if #g.undo > 50 then table.remove(g.undo, 1) end
  return changed
end

function M.take_back(g)
  local i = table.remove(g.undo)
  if not i then return nil end
  g.moves = g.moves - 1
  return M.press(g, i)
end

return M
