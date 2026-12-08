-- klotski/engine.lua -- 华容道 (4x5 sliding blocks): layout validator, moves,
-- bounded BFS solver and hint (S5 M1). UI-independent single-file module:
-- no require, no globals, no io/os/load.
--
-- Move metric (the classic one, 横刀立马 = 81): moving ONE piece to any cell
-- it can reach through empty space, turns included, is one move. Sliding the
-- same piece again right after continues the same move.
--
-- State code: a 60-bit integer, 3 bits per cell (cell i at bits 3(i-1)):
-- 0 empty, 1 soldier, 2/3 vertical top/bottom, 4/5 horizontal left/right,
-- 6 Cao Cao. Pieces of the same shape are interchangeable, so the code is
-- canonical. The hint BFS stores one integer -> integer entry per state and
-- is capped by max_states (memory ~ 40 B per state).

local M = {}

local W, H = 4, 5
local EMPTY, SOLDIER, VTOP, VBOT, HLEFT, HRIGHT, CAO = 0, 1, 2, 3, 4, 5, 6
M.W, M.H = W, H

-- kind -> footprint {dx, dy, type}
local SHAPE = {
  S = {{0, 0, SOLDIER}},
  V = {{0, 0, VTOP}, {0, 1, VBOT}},
  H = {{0, 0, HLEFT}, {1, 0, HRIGHT}},
  C = {{0, 0, CAO}, {1, 0, CAO}, {0, 1, CAO}, {1, 1, CAO}},
}
M.SHAPE = SHAPE
local SIZE = {S = {1, 1}, V = {1, 2}, H = {2, 1}, C = {2, 2}}
local DIRS = {up = {0, -1}, down = {0, 1}, left = {-1, 0}, right = {1, 0}}
M.DIRS = DIRS

local function cell(x, y) return y * W + x + 1 end

local function get(code, i) return (code >> (3 * (i - 1))) & 7 end

local function put(code, kind, x, y)
  for _, f in ipairs(SHAPE[kind]) do
    code = code | (f[3] << (3 * (cell(x + f[1], y + f[2]) - 1)))
  end
  return code
end

local function clear(code, kind, x, y)
  for _, f in ipairs(SHAPE[kind]) do
    code = code & ~(7 << (3 * (cell(x + f[1], y + f[2]) - 1)))
  end
  return code
end

local function fits(code, kind, x, y)
  local sz = SIZE[kind]
  if x < 0 or y < 0 or x + sz[1] > W or y + sz[2] > H then return false end
  for _, f in ipairs(SHAPE[kind]) do
    if get(code, cell(x + f[1], y + f[2])) ~= EMPTY then return false end
  end
  return true
end

-- Pieces of a code: list of {kind, x, y} in row-major order of their anchor.
function M.pieces_of(code)
  local list, seen_cao = {}, false
  for i = 1, W * H do
    local t = get(code, i)
    local x, y = (i - 1) % W, (i - 1) // W
    if t == SOLDIER then
      list[#list + 1] = {"S", x, y}
    elseif t == VTOP then
      list[#list + 1] = {"V", x, y}
    elseif t == HLEFT then
      list[#list + 1] = {"H", x, y}
    elseif t == CAO and not seen_cao then
      seen_cao = true
      list[#list + 1] = {"C", x, y}
    end
  end
  return list
end

-- Hot path for the solver: numeric kinds and flat footprint tables, no
-- allocation per state. Kind k: 1 soldier, 2 vertical, 3 horizontal, 4 Cao.
local KW, KH = {1, 1, 2, 2}, {1, 2, 1, 2}
local KN = {1, 2, 2, 4}
local KOFF = {{0}, {0, W}, {0, 1}, {0, 1, W, W + 1}} -- cell offsets from the anchor
local KTYPE = {{SOLDIER}, {VTOP, VBOT}, {HLEFT, HRIGHT}, {CAO, CAO, CAO, CAO}}
local SX, SY = {0, 0, -1, 1}, {-1, 1, 0, 0}
local QX, QY = {}, {} -- reused BFS queue for one piece's positions

local function kput(code, k, a) -- a = anchor cell (1-based)
  local off, typ = KOFF[k], KTYPE[k]
  for j = 1, KN[k] do code = code | (typ[j] << (3 * (a + off[j] - 1))) end
  return code
end

local function kclear(code, k, a)
  local off = KOFF[k]
  for j = 1, KN[k] do code = code & ~(7 << (3 * (a + off[j] - 1))) end
  return code
end

local function kfits(code, k, x, y)
  if x < 0 or y < 0 or x + KW[k] > W or y + KH[k] > H then return false end
  local a, off = y * W + x + 1, KOFF[k]
  for j = 1, KN[k] do
    if (code >> (3 * (a + off[j] - 1))) & 7 ~= EMPTY then return false end
  end
  return true
end

-- Appends every state one move away from `code` to out[n+1..]; returns new n.
local function expand(code, out, n)
  local seen_cao = false
  for i = 1, W * H do
    local t = (code >> (3 * (i - 1))) & 7
    local k = (t == SOLDIER and 1) or (t == VTOP and 2) or (t == HLEFT and 3) or nil
    if t == CAO and not seen_cao then
      seen_cao = true
      k = 4
    end
    if k then
      local x0, y0 = (i - 1) % W, (i - 1) // W
      local base = kclear(code, k, i)
      local seen = 1 << (i - 1)
      QX[1], QY[1] = x0, y0
      local head, tail = 1, 1
      while head <= tail do
        local x, y = QX[head], QY[head]
        head = head + 1
        for s = 1, 4 do
          local nx, ny = x + SX[s], y + SY[s]
          if kfits(base, k, nx, ny) then
            local bit = 1 << (ny * W + nx)
            if seen & bit == 0 then
              seen = seen | bit
              tail = tail + 1
              QX[tail], QY[tail] = nx, ny
              n = n + 1
              out[n] = kput(base, k, ny * W + nx + 1)
            end
          end
        end
      end
    end
  end
  return n
end
M.expand = expand

function M.is_solved_code(code)
  return get(code, cell(1, 3)) == CAO and get(code, cell(2, 4)) == CAO
end

-- ------------------------------------------------------------- layouts --

-- Layout: 5 strings of 4 chars; "." empty, every piece its own letter.
-- Returns pieces {kind, x, y, id} or nil, error.
function M.parse(rows)
  if type(rows) ~= "table" or #rows ~= H then return nil, "need 5 rows" end
  local cells = {}
  for y = 1, H do
    if type(rows[y]) ~= "string" or #rows[y] ~= W then return nil, "row " .. y .. " needs 4 cells" end
    for x = 1, W do
      local ch = rows[y]:sub(x, x)
      if ch ~= "." then
        cells[ch] = cells[ch] or {}
        local c = cells[ch]
        c[#c + 1] = {x - 1, y - 1}
      end
    end
  end
  local pieces, cao, used = {}, 0, 0
  for id, list in pairs(cells) do
    local minx, miny, maxx, maxy = 9, 9, -1, -1
    for _, p in ipairs(list) do
      minx, miny = math.min(minx, p[1]), math.min(miny, p[2])
      maxx, maxy = math.max(maxx, p[1]), math.max(maxy, p[2])
    end
    local w, h = maxx - minx + 1, maxy - miny + 1
    if w * h ~= #list then return nil, "piece " .. id .. " is not a rectangle" end
    local kind = (w == 1 and h == 1 and "S") or (w == 1 and h == 2 and "V")
      or (w == 2 and h == 1 and "H") or (w == 2 and h == 2 and "C") or nil
    if not kind then return nil, "piece " .. id .. " has a bad size" end
    if kind == "C" then cao = cao + 1 end
    used = used + #list
    pieces[#pieces + 1] = {kind = kind, x = minx, y = miny, id = id}
  end
  if cao ~= 1 then return nil, "need exactly one 2x2 piece" end
  if used ~= W * H - 2 then return nil, "need exactly two empty cells" end
  table.sort(pieces, function(a, b)
    if a.y ~= b.y then return a.y < b.y end
    return a.x < b.x
  end)
  return pieces
end

function M.code_of(pieces)
  local code = 0
  for _, p in ipairs(pieces) do code = put(code, p.kind, p.x, p.y) end
  return code
end

-- Layout strings for a code (letters in anchor order; "C" is Cao Cao).
function M.layout_of(code)
  local grid = {}
  for i = 1, W * H do grid[i] = "." end
  local letters, k = "ABDEFGHIJKLMNOPQ", 0
  for _, p in ipairs(M.pieces_of(code)) do
    local ch
    if p[1] == "C" then
      ch = "C"
    else
      k = k + 1
      ch = letters:sub(k, k)
    end
    for _, f in ipairs(SHAPE[p[1]]) do grid[cell(p[2] + f[1], p[3] + f[2])] = ch end
  end
  local rows = {}
  for y = 0, H - 1 do rows[y + 1] = table.concat(grid, "", y * W + 1, y * W + W) end
  return rows
end

-- ---------------------------------------------------------------- solver --

local function path_to(parent, goal)
  local rev, c = {}, goal
  while c do
    rev[#rev + 1] = c
    c = parent[c]
  end
  local path = {}
  for i = #rev, 1, -1 do path[#path + 1] = rev[i] end
  return path
end

-- Breadth-first search from `start` to a solved state (or to any code in
-- opts.stop). opts.max_states caps the states stored. Returns path (list of
-- codes, start first) and the number of states, or nil, reason, states.
function M.solve(start, opts)
  opts = opts or {}
  local max_states, stop = opts.max_states or math.maxinteger, opts.stop
  local parent = {[start] = false}
  local queue, head, tail, count = {start}, 1, 1, 1
  local buf = {}
  while head <= tail do
    local cur = queue[head]
    queue[head] = nil
    head = head + 1
    if M.is_solved_code(cur) or (stop and stop[cur]) then
      return path_to(parent, cur), count
    end
    local n = expand(cur, buf, 0)
    for k = 1, n do
      local nb = buf[k]
      if parent[nb] == nil then
        parent[nb] = cur
        count = count + 1
        if count > max_states then return nil, "limit", count end
        tail = tail + 1
        queue[tail] = nb
      end
    end
  end
  return nil, "unsolvable", count
end

-- Number of states reachable from start (host tool / tests; unbounded).
function M.reachable(start)
  local seen, queue, head, tail = {[start] = true}, {start}, 1, 1
  local buf = {}
  while head <= tail do
    local cur = queue[head]
    queue[head] = nil
    head = head + 1
    local n = expand(cur, buf, 0)
    for k = 1, n do
      local nb = buf[k]
      if not seen[nb] then
        seen[nb] = true
        tail = tail + 1
        queue[tail] = nb
      end
    end
  end
  return tail
end

-- Move encoding for stored solutions: anchor cell before / after, as letters
-- a..t (cells 1..20). Two characters per move.
local function anchor_char(x, y)
  local i = cell(x, y)
  return string.char(96 + i)
end

-- The (kind, from, to) of the move between two consecutive codes.
function M.diff_move(a, b)
  local pa, pb = M.pieces_of(a), M.pieces_of(b)
  local function key(p) return p[1] .. p[2] .. p[3] end
  local inb, ina = {}, {}
  for _, p in ipairs(pb) do inb[key(p)] = p end
  for _, p in ipairs(pa) do ina[key(p)] = p end
  local from, to
  for _, p in ipairs(pa) do if not inb[key(p)] then from = p end end
  for _, p in ipairs(pb) do if not ina[key(p)] then to = p end end
  if not from or not to or from[1] ~= to[1] then return nil end
  return from[1], from, to
end

function M.encode_path(path)
  local t = {}
  for k = 2, #path do
    local _, from, to = M.diff_move(path[k - 1], path[k])
    t[#t + 1] = anchor_char(from[2], from[3]) .. anchor_char(to[2], to[3])
  end
  return table.concat(t)
end

-- Replays an encoded solution from a code. Returns the list of codes, or
-- nil and the failing move number.
function M.replay(code, moves)
  local path = {code}
  local buf = {}
  for k = 1, #moves, 2 do
    local fi = moves:byte(k) - 96
    local ti = moves:byte(k + 1) - 96
    local fx, fy = (fi - 1) % W, (fi - 1) // W
    local tx, ty = (ti - 1) % W, (ti - 1) // W
    local kind = nil
    for _, p in ipairs(M.pieces_of(code)) do
      if p[2] == fx and p[3] == fy then kind = p[1] end
    end
    if not kind then return nil, (k + 1) // 2 end
    local target = put(clear(code, kind, fx, fy), kind, tx, ty)
    local n, ok = expand(code, buf, 0), false
    for j = 1, n do if buf[j] == target then ok = true end end
    if not ok then return nil, (k + 1) // 2 end
    code = target
    path[#path + 1] = code
  end
  return path
end

-- code -> moves left to the goal along a stored optimal path (hint shortcut).
function M.path_index(path)
  local idx = {}
  for k = 1, #path do idx[path[k]] = #path - k end
  return idx
end

-- ------------------------------------------------------------------ game --

local GENERALS = {"张飞", "赵云", "马超", "黄忠", "关羽"}

function M.new_game(rows)
  local pieces, err = M.parse(rows)
  if not pieces then error("klotski: " .. err, 2) end
  local v, guan = 0, false
  for _, p in ipairs(pieces) do
    if p.kind == "C" then
      p.name = "曹操"
    elseif p.kind == "S" then
      p.name = "兵"
    elseif p.kind == "H" and not guan then
      p.name = "关羽"
      guan = true
    else
      v = v % 4 + 1
      p.name = GENERALS[v]
    end
  end
  return {pieces = pieces, moves = 0, last = nil, history = {}, start = M.code_of(pieces)}
end

function M.code(game) return M.code_of(game.pieces) end
function M.solved(game) return M.is_solved_code(M.code(game)) end

function M.piece_at(game, x, y)
  for k, p in ipairs(game.pieces) do
    local sz = SIZE[p.kind]
    if x >= p.x and x < p.x + sz[1] and y >= p.y and y < p.y + sz[2] then return k end
  end
  return nil
end

local function without(game, k)
  local code = 0
  for j, p in ipairs(game.pieces) do
    if j ~= k then code = put(code, p.kind, p.x, p.y) end
  end
  return code
end

function M.can_slide(game, k, dir)
  local d = DIRS[dir]
  local p = game.pieces[k]
  if not d or not p then return false end
  return fits(without(game, k), p.kind, p.x + d[1], p.y + d[2])
end

-- Moves piece k one cell. Counts a new move only when another piece moved
-- last. Returns true and the cells (x, y list) to repaint.
function M.slide(game, k, dir)
  if not M.can_slide(game, k, dir) then return false end
  local p, d = game.pieces[k], DIRS[dir]
  game.history[#game.history + 1] = {k, p.x, p.y, game.last, game.moves}
  local sz = SIZE[p.kind]
  local dirty = {}
  for yy = math.min(p.y, p.y + d[2]), math.max(p.y, p.y + d[2]) + sz[2] - 1 do
    for xx = math.min(p.x, p.x + d[1]), math.max(p.x, p.x + d[1]) + sz[1] - 1 do
      dirty[#dirty + 1] = {xx, yy}
    end
  end
  p.x, p.y = p.x + d[1], p.y + d[2]
  if game.last ~= k then game.moves = game.moves + 1 end
  game.last = k
  return true, dirty
end

-- Moves piece k straight to (x, y) if reachable (hint / tap-to-target).
function M.move_to(game, k, x, y)
  local p = game.pieces[k]
  local base = without(game, k)
  local target = put(base, p.kind, x, y)
  local buf = {}
  local n = expand(M.code(game), buf, 0)
  for j = 1, n do
    if buf[j] == target then
      game.history[#game.history + 1] = {k, p.x, p.y, game.last, game.moves}
      p.x, p.y = x, y
      if game.last ~= k then game.moves = game.moves + 1 end
      game.last = k
      return true
    end
  end
  return false
end

function M.undo(game)
  local h = game.history[#game.history]
  if not h then return false end
  game.history[#game.history] = nil
  local p = game.pieces[h[1]]
  p.x, p.y = h[2], h[3]
  game.last, game.moves = h[4], h[5]
  return true
end

-- Hint: the next piece and its target. opts.max_states (default 1500, about
-- 3k VM instructions per state when the cap is hit) bounds the search;
-- opts.index (M.path_index of a stored optimal path) lets it stop as soon as
-- it reaches that path. Returns {piece, x, y, left} or nil, reason.
function M.hint(game, opts)
  opts = opts or {}
  local start = M.code(game)
  if M.is_solved_code(start) then return nil, "solved" end
  local index = opts.index
  if index and index[start] then
    -- already on the stored path: follow it without searching
    local want = index[start] - 1
    local buf = {}
    local n = expand(start, buf, 0)
    for j = 1, n do
      if index[buf[j]] == want then return M._hint_for(game, start, buf[j], want + 1) end
    end
  end
  local path, why = M.solve(start, {max_states = opts.max_states or 1500, stop = index})
  if not path then return nil, why end
  local left = #path - 1 + (index and index[path[#path]] or 0)
  return M._hint_for(game, start, path[2], left)
end

function M._hint_for(game, code, next_code, left)
  local kind, from, to = M.diff_move(code, next_code)
  if not kind then return nil, "internal" end
  for k, p in ipairs(game.pieces) do
    if p.kind == kind and p.x == from[2] and p.y == from[3] then
      return {piece = k, x = to[2], y = to[3], left = left}
    end
  end
  return nil, "internal"
end

-- Save: "kzv1;<level id>;<moves>;<positions: per piece 2 digits x y>".
function M.encode(game, level_id)
  local t = {}
  for k, p in ipairs(game.pieces) do t[k] = p.x .. p.y end
  return string.format("kzv1;%s;%d;%s", level_id, game.moves, table.concat(t))
end

-- Restores positions onto a fresh game of the same level.
function M.decode(s, rows)
  if type(s) ~= "string" then return nil, "bad save" end
  local id, moves, pos = s:match("^kzv1;([%w_%-]+);(%d+);(%d*)$")
  if not id then return nil, "bad save" end
  local game = M.new_game(rows)
  if #pos ~= 2 * #game.pieces then return nil, "bad positions" end
  for k, p in ipairs(game.pieces) do
    p.x = tonumber(pos:sub(2 * k - 1, 2 * k - 1))
    p.y = tonumber(pos:sub(2 * k, 2 * k))
  end
  -- every piece inside the board and no overlaps
  local code = 0
  for _, p in ipairs(game.pieces) do
    local before = code
    local sz = SIZE[p.kind]
    if p.x + sz[1] > W or p.y + sz[2] > H then return nil, "off board" end
    if not fits(before, p.kind, p.x, p.y) then return nil, "overlap" end
    code = put(code, p.kind, p.x, p.y)
  end
  game.moves = tonumber(moves)
  return game, id
end

return M
