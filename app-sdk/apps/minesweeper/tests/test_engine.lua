-- Tests for minesweeper/engine.lua (host only, deterministic seeds).
local T = ...
local E = T.load("apps/minesweeper/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "minesweeper"

local function count_mines(g)
  local n = 0
  for i = 1, g.w * g.h do if g.mine[i] then n = n + 1 end end
  return n
end

-- Reference flood (recursive, obviously correct) to compare against.
local function ref_flood(g, i, seen)
  seen = seen or {}
  if seen[i] or g.mine[i] or g.state[i] == E.FLAG then return seen end
  seen[i] = true
  if g.adj[i] == 0 then
    E.each_neighbour(g, i, function(j) ref_flood(g, j, seen) end)
  end
  return seen
end

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("first click is safe and opens an area (many seeds, all presets)", function()
  for name, p in pairs(E.PRESETS) do
    for seed = 1, 150 do
      local rng = R.new(name .. seed)
      local g = E.new(p.w, p.h, p.mines)
      local first = rng:int(1, p.w * p.h)
      local changed = E.reveal(g, first, rng)
      T.eq(count_mines(g), p.mines)
      T.eq(g.mine[first], false)
      E.each_neighbour(g, first, function(j) T.eq(g.mine[j], false, "neighbour mine") end)
      T.eq(g.adj[first], 0)
      T.ok(#changed >= 4, "first click opens an area")
      T.ok(g.status == "playing" or g.status == "won")
    end
  end
end)

T.test("first click in corners and edges", function()
  for _, first in ipairs({1, 9, 73, 81, 5, 37}) do
    local rng = R.new(first)
    local g = E.new(9, 9, 10)
    E.reveal(g, first, rng)
    T.eq(g.mine[first], false)
    T.eq(g.adj[first], 0)
  end
end)

T.test("dense boards: neighbours spared only when there is room", function()
  local rng = R.new(3)
  local g = E.new(9, 9, 72) -- exactly 81 - 9
  E.reveal(g, 41, rng)
  T.eq(count_mines(g), 72)
  T.eq(g.adj[41], 0)
  T.eq(g.status, "won") -- the spared 3x3 is the only free area: one click wins
  local g2 = E.new(9, 9, 75) -- not enough room: only the clicked cell is spared
  E.reveal(g2, 41, rng)
  T.eq(count_mines(g2), 75)
  T.eq(g2.mine[41], false)
  T.eq(g2.state[41], E.OPEN)
end)

T.test("adjacency numbers on a fixed layout", function()
  local g = E.from_layout({
    "*..",
    "...",
    "..*",
  })
  T.same(g.adj, {0, 1, 0, 1, 2, 1, 0, 1, 0})
end)

T.test("flood reveal matches the reference and stops at numbers", function()
  for seed = 1, 60 do
    local rng = R.new(seed)
    local g = E.new(16, 16, 40)
    E.place_mines(g, rng, 1)
    g.status = "playing"
    -- pick a random zero cell, compare
    local zeros = {}
    for i = 1, 256 do if not g.mine[i] and g.adj[i] == 0 then zeros[#zeros + 1] = i end end
    local start = zeros[rng:int(1, #zeros)]
    local want = ref_flood(g, start)
    local changed = E.reveal(g, start, rng)
    local got = {}
    for _, i in ipairs(changed) do got[i] = true end
    if g.status == "won" then
      for i in pairs(got) do if not g.mine[i] then T.ok(want[i]) end end
    else
      T.same(got, want)
    end
    for i in pairs(got) do T.eq(g.mine[i], false) end
  end
end)

T.test("flags block reveal and flood; mines_left", function()
  local g = E.from_layout({
    "....",
    "....",
    "...*",
  })
  E.toggle_flag(g, 1)
  T.eq(E.mines_left(g), 0)
  T.eq(#E.reveal(g, 1, nil), 0)
  local changed = E.reveal(g, 6, nil) -- zero cell: floods but skips the flag
  T.eq(g.state[1], E.FLAG)
  T.ok(#changed > 0)
  T.eq(g.status, "playing")
  E.toggle_flag(g, 1)
  T.eq(g.state[1], E.HIDDEN)
  local c2 = E.reveal(g, 1, nil)
  T.eq(#c2, 2) -- cell 1, plus the mine auto-flagged on the win
  T.eq(g.status, "won")
  T.eq(g.state[12], E.FLAG) -- the mine gets auto-flagged on win
end)

T.test("losing reveals all mines and marks the exploded one", function()
  local g = E.from_layout({"*.*", "...", "*.."})
  local changed = E.reveal(g, 1, nil)
  T.eq(g.status, "lost")
  T.eq(g.exploded, 1)
  T.eq(#changed, 3)
  T.eq(E.view(g, 1), "boom")
  T.eq(E.view(g, 3), "mine")
  T.eq(#E.reveal(g, 5, nil), 0, "no moves after the end")
end)

T.test("chord opens around a satisfied number; wrong flag loses", function()
  local g = E.from_layout({"*..", "...", "..."})
  E.reveal(g, 5, nil)
  T.eq(E.view(g, 5), "1")
  T.eq(#E.chord(g, 5), 0, "not satisfied yet")
  E.toggle_flag(g, 1)
  local changed = E.chord(g, 5)
  T.ok(#changed >= 7)
  T.eq(g.status, "won")

  local g2 = E.from_layout({"*..", "...", "..."})
  E.reveal(g2, 5, nil)
  E.toggle_flag(g2, 2) -- wrong flag
  E.chord(g2, 5)
  T.eq(g2.status, "lost")
  T.eq(g2.exploded, 1)
end)

T.test("random full games terminate and are consistent", function()
  local wins = 0
  for seed = 1, 40 do
    local rng = R.new(seed * 13)
    local g = E.new(9, 9, 10)
    local steps = 0
    E.reveal(g, rng:int(1, 81), rng)
    while g.status == "playing" and steps < 200 do
      steps = steps + 1
      -- play only safe moves (we peek at the mines): a "perfect" player
      local i
      repeat i = rng:int(1, 81) until g.state[i] == E.HIDDEN and not g.mine[i]
      E.reveal(g, i, rng)
    end
    T.eq(g.status, "won")
    wins = wins + 1
    local opened = 0
    for k = 1, 81 do if g.state[k] == E.OPEN then opened = opened + 1 end end
    T.eq(opened, 81 - 10)
  end
  T.eq(wins, 40)
end)

T.test("encode / decode round trip", function()
  local rng = R.new(8)
  local g = E.new(12, 18, 36)
  T.ok(E.decode(E.encode(g)), "unplaced board")
  E.reveal(g, 100, rng)
  E.toggle_flag(g, 1)
  local s = E.encode(g)
  T.ok(#s < 260, "size " .. #s)
  local h = assert(E.decode(s))
  T.same(h.mine, g.mine)
  T.same(h.state, g.state)
  T.same(h.adj, g.adj)
  T.eq(h.opened, g.opened)
  T.eq(h.flags, g.flags)
  T.eq(h.status, g.status)
  T.eq(E.decode("msv1;3;3;1;playing;0;aaaaaaaaa"), nil, "mine count mismatch")
  T.eq(E.decode("junk"), nil)
end)

T.test("bad boards raise", function()
  T.raises(function() E.new(3, 3, 9) end, "bad board")
  T.raises(function() E.new(1, 3, 1) end, "bad board")
end)

T.test("metrics", function()
  local kb = T.module_kb("apps/" .. APP .. "/engine.lua")
  T.metric(APP, "module_kb", kb, "KiB")
  local rng = R.new(5)
  local m = T.measure(function()
    local g = E.new(12, 18, 36)
    E.reveal(g, 1, rng)
    return g
  end)
  T.metric(APP, "state_12x18_kb", m.retained_kb, "KiB")
  T.metric(APP, "first_click_12x18_instr", m.instr, "VM instr")
end)
