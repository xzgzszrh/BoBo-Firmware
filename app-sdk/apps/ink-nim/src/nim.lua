-- nim.lua: Nim against the device. Take any number of stones from one heap per turn.
-- Normal play: whoever takes the last stone wins; misere: whoever takes it loses.
-- best() is the perfect move (nil in a lost position); the casual opponent plays it half of the time.
local M = {}

M.LAYOUTS = {{1, 3, 5}, {3, 4, 5}, {1, 3, 5, 7}, {2, 4, 6}}

function M.new(layout, misere, level, ai_first)
  local g = {h = {}, layout = layout, misere = misere, level = level, turn = ai_first and "ai" or "you", hist = {}, last = nil}
  for i, v in ipairs(M.LAYOUTS[layout]) do g.h[i] = v end
  return g
end

function M.left(g)
  local k = 0
  for _, v in ipairs(g.h) do k = k + v end
  return k
end

-- Winner once the heaps are empty: "you" / "ai"; nil while stones remain.
function M.winner(g)
  if M.left(g) > 0 then return nil end
  local took_last = g.last.who
  if g.misere then return took_last == "you" and "ai" or "you" end
  return took_last
end

function M.take(g, p, k)
  if g.turn == "you" then
    local snap = {}
    for i, v in ipairs(g.h) do snap[i] = v end
    g.hist[#g.hist + 1] = snap
  end
  g.h[p] = g.h[p] - k
  g.last = {who = g.turn, p = p, k = k}
  g.turn = g.turn == "you" and "ai" or "you"
end

-- Back to before your last move (the reply goes too).
function M.undo(g)
  local snap = table.remove(g.hist)
  if not snap then return false end
  g.h, g.turn, g.last = snap, "you", nil
  return true
end

function M.best(g)
  local h = g.h
  if g.misere then
    local big, ones, bigp = 0, 0, nil
    for p, v in ipairs(h) do
      if v > 1 then big, bigp = big + 1, p elseif v == 1 then ones = ones + 1 end
    end
    if big == 0 then
      if ones % 2 == 0 then
        for p, v in ipairs(h) do if v == 1 then return p, 1 end end
      end
      return nil
    end
    if big == 1 then
      -- Leave an odd number of single stones.
      return bigp, ones % 2 == 1 and h[bigp] or h[bigp] - 1
    end
  end
  local x = 0
  for _, v in ipairs(h) do x = x ~ v end
  if x == 0 then return nil end
  for p, v in ipairs(h) do
    if v ~ x < v then return p, v - (v ~ x) end
  end
end

function M.random_move(g, rng)
  local heaps = {}
  for p, v in ipairs(g.h) do if v > 0 then heaps[#heaps + 1] = p end end
  local p = heaps[rng:int(1, #heaps)]
  return p, rng:int(1, g.h[p])
end

-- The device's move: level 2 always plays best(); level 1 half of the time. A lost position takes one stone
-- from the largest heap (it keeps the game going longest).
function M.ai(g, rng)
  if g.level == 1 and rng:int(1, 2) == 1 then return M.random_move(g, rng) end
  local p, k = M.best(g)
  if p then return p, k end
  local big = 1
  for q, v in ipairs(g.h) do if v > g.h[big] then big = q end end
  return big, 1
end

return M
