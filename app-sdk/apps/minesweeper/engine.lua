-- minesweeper/engine.lua -- Minesweeper rules, UI-independent (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. Randomness from
-- an injected rng (rng:int). Mines are placed on the first reveal so the
-- first opened cell and (when the board has room) its 8 neighbours are safe:
-- the first click always opens an area.
--
-- Cells 1..w*h row-major. Per cell: mine[i] (bool), adj[i] (0..8),
-- state[i] = HIDDEN | OPEN | FLAG. Every action returns the list of cells it
-- changed so the UI can repaint and partially refresh only those.

local M = {}

local HIDDEN, OPEN, FLAG = 0, 1, 2
M.HIDDEN, M.OPEN, M.FLAG = HIDDEN, OPEN, FLAG

M.PRESETS = {
  -- 3.97" 480x800 portrait: 9 columns of 48 px
  easy = {w = 9, h = 9, mines = 10},
  medium = {w = 9, h = 14, mines = 20},
  -- 4.7" 684x1216: 12 columns of 54 px
  large = {w = 12, h = 18, mines = 36},
}

function M.new(w, h, mines)
  if w < 2 or h < 2 or mines < 1 or mines > w * h - 1 then
    error("minesweeper: bad board " .. w .. "x" .. h .. "/" .. mines, 2)
  end
  local g = {w = w, h = h, mines = mines, mine = {}, adj = {}, state = {},
    placed = false, status = "ready", opened = 0, flags = 0, exploded = nil}
  for i = 1, w * h do
    g.mine[i] = false
    g.adj[i] = 0
    g.state[i] = HIDDEN
  end
  return g
end

-- Calls fn(j) for every neighbour j of i.
local function each_neighbour(g, i, fn)
  local w, h = g.w, g.h
  local x, y = (i - 1) % w, (i - 1) // w
  for dy = -1, 1 do
    local ny = y + dy
    if ny >= 0 and ny < h then
      for dx = -1, 1 do
        local nx = x + dx
        if (dx ~= 0 or dy ~= 0) and nx >= 0 and nx < w then fn(ny * w + nx + 1) end
      end
    end
  end
end
M.each_neighbour = each_neighbour

local function compute_adj(g)
  local mine, adj = g.mine, g.adj
  for i = 1, g.w * g.h do
    local n = 0
    each_neighbour(g, i, function(j) if mine[j] then n = n + 1 end end)
    adj[i] = n
  end
end

-- Places the mines avoiding `safe` and, if possible, its neighbours.
function M.place_mines(g, rng, safe)
  local n = g.w * g.h
  local banned = {[safe] = true}
  if n - 9 >= g.mines then
    each_neighbour(g, safe, function(j) banned[j] = true end)
  end
  local pool, k = {}, 0
  for i = 1, n do
    if not banned[i] then
      k = k + 1
      pool[k] = i
    end
  end
  -- partial Fisher-Yates: the first `mines` entries of a shuffled pool
  for t = 1, g.mines do
    local j = rng:int(t, k)
    pool[t], pool[j] = pool[j], pool[t]
    g.mine[pool[t]] = true
  end
  g.placed = true
  compute_adj(g)
end

-- For tests and fixed boards: rows of "*" (mine) and "." (free).
function M.from_layout(rows)
  local h, w = #rows, #rows[1]
  local mines = 0
  for _, r in ipairs(rows) do
    for c in r:gmatch(".") do if c == "*" then mines = mines + 1 end end
  end
  local g = M.new(w, h, mines)
  for y = 1, h do
    for x = 1, w do
      if rows[y]:sub(x, x) == "*" then g.mine[(y - 1) * w + x] = true end
    end
  end
  g.placed = true
  g.status = "playing"
  compute_adj(g)
  return g
end

local function finish_lost(g, i, changed)
  g.status = "lost"
  g.exploded = i
  for j = 1, g.w * g.h do
    if g.mine[j] and g.state[j] == HIDDEN then
      g.state[j] = OPEN
      changed[#changed + 1] = j
    end
  end
end

local function check_won(g, changed)
  if g.opened == g.w * g.h - g.mines then
    g.status = "won"
    for j = 1, g.w * g.h do
      if g.mine[j] and g.state[j] ~= FLAG then
        g.state[j] = FLAG
        g.flags = g.flags + 1
        changed[#changed + 1] = j
      end
    end
  end
end

-- Opens i and flood-fills from zero cells (iterative, no recursion).
local function open_from(g, i, changed)
  local state, adj, mine = g.state, g.adj, g.mine
  local stack, sp = {i}, 1
  while sp > 0 do
    local j = stack[sp]
    stack[sp] = nil
    sp = sp - 1
    if state[j] == HIDDEN and not mine[j] then
      state[j] = OPEN
      g.opened = g.opened + 1
      changed[#changed + 1] = j
      if adj[j] == 0 then
        each_neighbour(g, j, function(k)
          if state[k] == HIDDEN then
            sp = sp + 1
            stack[sp] = k
          end
        end)
      end
    end
  end
end

-- Reveal a cell. Returns the changed cells (empty when nothing happens).
function M.reveal(g, i, rng)
  local changed = {}
  if g.status == "won" or g.status == "lost" then return changed end
  if not g.placed then M.place_mines(g, rng, i) end
  g.status = "playing"
  if g.state[i] ~= HIDDEN then return changed end
  if g.mine[i] then
    g.state[i] = OPEN
    changed[1] = i
    finish_lost(g, i, changed)
    return changed
  end
  open_from(g, i, changed)
  check_won(g, changed)
  return changed
end

function M.toggle_flag(g, i)
  if g.status == "won" or g.status == "lost" then return {} end
  local s = g.state[i]
  if s == HIDDEN then
    g.state[i] = FLAG
    g.flags = g.flags + 1
  elseif s == FLAG then
    g.state[i] = HIDDEN
    g.flags = g.flags - 1
  else
    return {}
  end
  return {i}
end

-- Chord: on an open number whose flagged neighbours match it, open all other
-- hidden neighbours (wrong flags lose the game, as in the classic game).
function M.chord(g, i)
  local changed = {}
  if g.status ~= "playing" or g.state[i] ~= OPEN or g.adj[i] == 0 then return changed end
  local flags = 0
  each_neighbour(g, i, function(j) if g.state[j] == FLAG then flags = flags + 1 end end)
  if flags ~= g.adj[i] then return changed end
  local boom = nil
  each_neighbour(g, i, function(j)
    if g.state[j] == HIDDEN then
      if g.mine[j] then
        boom = boom or j
      else
        open_from(g, j, changed)
      end
    end
  end)
  if boom then
    g.state[boom] = OPEN
    changed[#changed + 1] = boom
    finish_lost(g, boom, changed)
    return changed
  end
  check_won(g, changed)
  return changed
end

-- What a cell shows: "hidden", "flag", "mine", "boom", or "0".."8".
function M.view(g, i)
  local s = g.state[i]
  if s == HIDDEN then return "hidden" end
  if s == FLAG then return "flag" end
  if g.mine[i] then return i == g.exploded and "boom" or "mine" end
  return tostring(g.adj[i])
end

function M.mines_left(g) return g.mines - g.flags end

-- Save: "msv1;w;h;mines;status;exploded;<cells>" with one char per cell:
-- a/b/c = free hidden/open/flag, d/e/f = mine hidden/open/flag.
-- 9x14 -> ~150 B, 12x18 -> ~240 B (well under the 2048 B value limit).
local CODE = "abcdef"
function M.encode(g)
  local t = {}
  for i = 1, g.w * g.h do
    local k = g.state[i] + (g.mine[i] and 3 or 0) + 1
    t[i] = CODE:sub(k, k)
  end
  return string.format("msv1;%d;%d;%d;%s;%d;%s", g.w, g.h, g.mines,
    g.placed and g.status or "ready", g.exploded or 0, g.placed and table.concat(t) or "")
end

function M.decode(s)
  if type(s) ~= "string" then return nil, "bad save" end
  local w, h, mines, status, exploded, cells = s:match("^msv1;(%d+);(%d+);(%d+);(%a+);(%d+);([a-f]*)$")
  if not w then return nil, "bad save" end
  w, h, mines, exploded = tonumber(w), tonumber(h), tonumber(mines), tonumber(exploded)
  if w < 2 or h < 2 or w * h > 2000 or mines < 1 or mines >= w * h then return nil, "bad size" end
  local g = M.new(w, h, mines)
  if status == "ready" then return g end
  if #cells ~= w * h then return nil, "bad cells" end
  local count = 0
  for i = 1, w * h do
    local k = cells:byte(i) - 97 -- 0..5
    g.mine[i] = k >= 3
    g.state[i] = k % 3
    if g.mine[i] then count = count + 1 end
    if g.state[i] == OPEN and not g.mine[i] then g.opened = g.opened + 1 end
    if g.state[i] == FLAG then g.flags = g.flags + 1 end
  end
  if count ~= mines then return nil, "mine count" end
  if status ~= "playing" and status ~= "won" and status ~= "lost" then return nil, "bad status" end
  g.placed, g.status = true, status
  g.exploded = exploded > 0 and exploded or nil
  compute_adj(g)
  return g
end

return M
