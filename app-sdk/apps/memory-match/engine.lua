-- memory-match/engine.lua -- 记忆翻牌 (pairs), turn-based for e-ink (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. The deck is
-- shuffled with an injected rng (rng:int / rng:shuffle, luakit/rng.lua).
--
-- No timed flip-back (e-ink): a mismatched pair stays face up until the next
-- tap, which first turns it down again and then handles the tap. Every call
-- returns the cards whose face changed, for partial refresh.

local M = {}

local DOWN, UP, DONE = 0, 1, 2
M.DOWN, M.UP, M.DONE = DOWN, UP, DONE

M.SIZES = {
  small = {rows = 4, cols = 4}, -- 8 pairs
  medium = {rows = 5, cols = 4}, -- 10 pairs (3.97" portrait)
  large = {rows = 6, cols = 6}, -- 18 pairs (4.7")
}

-- Shuffled deck of `pairs` symbol ids (1..pairs), each twice.
function M.new_deck(pairs, rng)
  local deck = {}
  for s = 1, pairs do
    deck[2 * s - 1] = s
    deck[2 * s] = s
  end
  rng:shuffle(deck, 2 * pairs)
  return deck
end

function M.new_game(rows, cols, rng)
  if (rows * cols) % 2 ~= 0 or rows * cols < 4 then error("memory: need an even card count >= 4", 2) end
  local n = rows * cols
  local g = {rows = rows, cols = cols, deck = M.new_deck(n // 2, rng), face = {},
    first = nil, shown = nil, moves = 0, found = 0, misses = 0, done = false}
  for i = 1, n do g.face[i] = DOWN end
  return g
end

-- Tap card i. Returns result, changed:
-- "first"    first card of a pair turned up
-- "match"    second card matches (both stay up as found)
-- "miss"     second card differs (both stay up until the next tap)
-- "won"      the last pair was found
-- "ignored"  card already up / found, or game over
function M.flip(g, i)
  local changed = {}
  if g.done or i < 1 or i > #g.deck then return "ignored", changed end
  if g.shown then -- turn the last mismatched pair down first
    for _, j in ipairs(g.shown) do
      g.face[j] = DOWN
      changed[#changed + 1] = j
    end
    g.shown = nil
  end
  if g.face[i] ~= DOWN then return "ignored", changed end
  g.face[i] = UP
  changed[#changed + 1] = i
  if not g.first then
    g.first = i
    return "first", changed
  end
  local a = g.first
  g.first = nil
  g.moves = g.moves + 1
  if g.deck[a] == g.deck[i] then
    g.face[a], g.face[i] = DONE, DONE
    g.found = g.found + 1
    if g.found * 2 == #g.deck then
      g.done = true
      return "won", changed
    end
    return "match", changed
  end
  g.misses = g.misses + 1
  g.shown = {a, i}
  return "miss", changed
end

-- Stars 1..3 from the moves used (perfect memory = pairs moves).
function M.rating(g)
  local pairs = #g.deck // 2
  if g.moves <= pairs + pairs // 2 then return 3 end
  if g.moves <= pairs * 2 then return 2 end
  return 1
end

-- Save: "mmv1;rows;cols;moves;misses;<deck as base-36 chars>;<faces 0/1/2>;first;shown"
local B36 = "0123456789abcdefghijklmnopqrstuvwxyz"
function M.encode(g)
  local d, f = {}, {}
  for i = 1, #g.deck do
    d[i] = B36:sub(g.deck[i] + 1, g.deck[i] + 1)
    f[i] = g.face[i]
  end
  local shown = g.shown and (g.shown[1] .. "," .. g.shown[2]) or ""
  return string.format("mmv1;%d;%d;%d;%d;%s;%s;%d;%s", g.rows, g.cols, g.moves, g.misses,
    table.concat(d), table.concat(f), g.first or 0, shown)
end

function M.decode(s)
  if type(s) ~= "string" then return nil, "bad save" end
  local rows, cols, moves, misses, deck, faces, first, shown =
    s:match("^mmv1;(%d+);(%d+);(%d+);(%d+);([0-9a-z]+);([012]+);(%d+);([%d,]*)$")
  if not rows then return nil, "bad save" end
  rows, cols = tonumber(rows), tonumber(cols)
  local n = rows * cols
  if n % 2 ~= 0 or #deck ~= n or #faces ~= n or n > 72 then return nil, "bad size" end
  local g = {rows = rows, cols = cols, deck = {}, face = {}, moves = tonumber(moves),
    misses = tonumber(misses), found = 0, first = nil, shown = nil, done = false}
  local count = {}
  for i = 1, n do
    local v = B36:find(deck:sub(i, i), 1, true) - 1
    g.deck[i] = v
    count[v] = (count[v] or 0) + 1
    g.face[i] = faces:byte(i) - 48
  end
  for v, c in pairs(count) do
    if c ~= 2 or v < 1 or v > n // 2 then return nil, "bad deck" end
  end
  local done = 0
  for i = 1, n do if g.face[i] == DONE then done = done + 1 end end
  g.found = done // 2
  g.done = g.found * 2 == n
  first = tonumber(first)
  if first > 0 then g.first = first end
  local a, b = shown:match("^(%d+),(%d+)$")
  if a then g.shown = {tonumber(a), tonumber(b)} end
  return g
end

return M
