-- Tests for memory-match/engine.lua (host only, deterministic seeds).
local T = ...
local E = T.load("apps/memory-match/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "memory-match"

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("deck holds every symbol exactly twice", function()
  for pairs_n = 2, 18 do
    local deck = E.new_deck(pairs_n, R.new(pairs_n))
    T.eq(#deck, 2 * pairs_n)
    local c = {}
    for _, v in ipairs(deck) do c[v] = (c[v] or 0) + 1 end
    for s = 1, pairs_n do T.eq(c[s], 2) end
  end
end)

T.test("shuffle is deterministic per seed and differs across seeds", function()
  local a = table.concat(E.new_deck(10, R.new(1)), ",")
  local b = table.concat(E.new_deck(10, R.new(1)), ",")
  local c = table.concat(E.new_deck(10, R.new(2)), ",")
  T.eq(a, b)
  T.ok(a ~= c)
end)

T.test("shuffle spreads a symbol uniformly over positions (chi-square)", function()
  local rng = R.new(99)
  local n, trials = 16, 16000
  local hits = {}
  for i = 1, n do hits[i] = 0 end
  for _ = 1, trials do
    local deck = E.new_deck(8, rng)
    for i = 1, n do if deck[i] == 1 then hits[i] = hits[i] + 1 end end
  end
  local e, chi = trials * 2 / n, 0
  for i = 1, n do chi = chi + (hits[i] - e) ^ 2 / e end
  T.ok(chi < 37.7, "chi2 " .. chi) -- 15 dof, p = 0.001
end)

T.test("flip state machine: first, miss, auto turn-down, match, won", function()
  local g = E.new_game(2, 2, R.new(1))
  g.deck = {1, 2, 1, 2}
  local r, ch = E.flip(g, 1)
  T.eq(r, "first")
  T.same(ch, {1})
  T.eq((E.flip(g, 1)), "ignored")
  r, ch = E.flip(g, 2)
  T.eq(r, "miss")
  T.same(ch, {2})
  T.eq(g.face[1], E.UP)
  T.eq(g.face[2], E.UP)
  -- next tap turns the pair down, then flips the tapped card
  r, ch = E.flip(g, 3)
  T.eq(r, "first")
  T.same(ch, {1, 2, 3})
  T.eq(g.face[1], E.DOWN)
  r = E.flip(g, 1)
  T.eq(r, "match")
  T.eq(g.face[1], E.DONE)
  T.eq((E.flip(g, 1)), "ignored")
  E.flip(g, 2)
  r = E.flip(g, 4)
  T.eq(r, "won")
  T.ok(g.done)
  T.eq(g.moves, 3)
  T.eq(g.misses, 1)
  T.eq((E.flip(g, 2)), "ignored")
end)

T.test("tapping a card of the shown pair re-flips it as the first card", function()
  local g = E.new_game(2, 2, R.new(1))
  g.deck = {1, 2, 1, 2}
  E.flip(g, 1)
  E.flip(g, 2) -- miss
  local r, ch = E.flip(g, 2)
  T.eq(r, "first")
  T.same(ch, {1, 2, 2})
  T.eq(g.face[2], E.UP)
  T.eq(g.face[1], E.DOWN)
end)

T.test("perfect-memory player finishes every board; rating", function()
  for name, sz in pairs(E.SIZES) do
    local g = E.new_game(sz.rows, sz.cols, R.new(name))
    local where = {}
    for i, v in ipairs(g.deck) do
      where[v] = where[v] or {}
      table.insert(where[v], i)
    end
    for v = 1, #g.deck // 2 do
      E.flip(g, where[v][1])
      E.flip(g, where[v][2])
    end
    T.ok(g.done, name)
    T.eq(g.misses, 0)
    T.eq(E.rating(g), 3)
  end
end)

T.test("encode / decode round trip, including a shown miss", function()
  local g = E.new_game(5, 4, R.new(3))
  E.flip(g, 1)
  local i = 2
  while g.deck[i] == g.deck[1] do i = i + 1 end
  E.flip(g, i)
  local s = E.encode(g)
  T.ok(#s < 80, "size " .. #s)
  local h = assert(E.decode(s))
  T.same(h.deck, g.deck)
  T.same(h.face, g.face)
  T.same(h.shown, g.shown)
  T.eq(h.moves, g.moves)
  T.eq(E.decode("mmv1;2;2;0;0;1111;0000;0;"), nil, "bad deck")
  T.eq(E.decode("x"), nil)
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
  local m = T.measure(E.new_game, 6, 6, R.new(1))
  T.metric(APP, "state_6x6_kb", m.retained_kb, "KiB")
end)
