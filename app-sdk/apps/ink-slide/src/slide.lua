-- slide.lua: the n x n sliding-tile puzzle (n = 3 is the eight puzzle). g.t[i] = tile number, 0 = the blank.
-- Shuffles by random legal blank moves from the solved board, so every deal is solvable.
local M = {}

function M.solved(g)
  local n2 = g.n * g.n
  for i = 1, n2 - 1 do
    if g.t[i] ~= i then return false end
  end
  return true
end

function M.blank(g)
  for i = 1, g.n * g.n do
    if g.t[i] == 0 then return i end
  end
end

-- Slides the tiles between tile i and the blank (same row or column) one step toward the blank.
-- Returns the changed cells, or nil when i is not in line with the blank.
function M.push(g, i)
  local n, b = g.n, M.blank(g)
  local step
  if i == b then return nil end
  if (i - 1) // n == (b - 1) // n then step = i < b and -1 or 1
  elseif (i - b) % n == 0 then step = i < b and -n or n
  else return nil end
  local changed = {}
  local j = b
  while j ~= i do
    g.t[j] = g.t[j + step]
    changed[#changed + 1] = j
    j = j + step
  end
  g.t[i] = 0
  changed[#changed + 1] = i
  g.moves = g.moves + 1
  return changed
end

-- dir = the way a tile moves into the blank: "up" moves the tile below the blank up.
function M.slide(g, dir)
  local n, b = g.n, M.blank(g)
  local r, c = (b - 1) // n, (b - 1) % n
  if dir == "up" and r < n - 1 then return M.push(g, b + n) end
  if dir == "down" and r > 0 then return M.push(g, b - n) end
  if dir == "left" and c < n - 1 then return M.push(g, b + 1) end
  if dir == "right" and c > 0 then return M.push(g, b - 1) end
  return nil
end

function M.new(n, rng)
  local g = {n = n, t = {}, moves = 0}
  for i = 1, n * n - 1 do g.t[i] = i end
  g.t[n * n] = 0
  local dirs, back = {"up", "down", "left", "right"}, {up = "down", down = "up", left = "right", right = "left"}
  local last
  repeat
    for _ = 1, n * n * 25 do
      local d = dirs[rng:int(1, 4)]
      if d ~= back[last] and M.slide(g, d) then last = d end
    end
  until not M.solved(g)
  g.moves = 0
  return g
end

-- Tiles already in their home cell (for the progress line).
function M.placed(g)
  local k = 0
  for i = 1, g.n * g.n - 1 do
    if g.t[i] == i then k = k + 1 end
  end
  return k
end

return M
