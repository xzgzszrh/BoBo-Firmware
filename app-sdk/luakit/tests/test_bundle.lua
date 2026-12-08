-- Bundles every app's modules into one chunk (as main.lua would carry them),
-- loads the raw and the comment-stripped bundle in the sandbox, smoke-tests
-- it and checks the 64 KiB single-entry limit of the API 7 draft, leaving at
-- least 16 KiB for the UI code.
local T = ...
local B = dofile(T.root .. "/luakit/bundle.lua")
local LIMIT, UI_RESERVE = 65536, 16384

local SMOKE = {
  ["game-2048"] = function(m) local g = m.engine.start(m.rng.new(1)); return m.engine.move(g, "left", m.rng.new(2)) ~= nil end,
  ["sudoku"] = function(m) return m.engine.generate(m.rng.new(1), "easy").clues >= 36 end,
  ["minesweeper"] = function(m) local g = m.engine.new(9, 9, 10); return #m.engine.reveal(g, 41, m.rng.new(1)) > 0 end,
  ["gomoku"] = function(m) local g = m.engine.new(15); m.engine.place(g, 113); return m.engine.ai_move(g) ~= nil end,
  ["klotski"] = function(m) local g = m.engine.new_game(m.levels[1].rows); return m.engine.hint(g) ~= nil end,
  ["memory-match"] = function(m) return #m.engine.new_deck(8, m.rng.new(1)) == 16 end,
  ["game-24"] = function(m) return m.engine.solve({3, 3, 8, 8}) ~= nil end,
  ["focus-timer"] = function(m) local st = m.engine.new(); return m.engine.start(st, 1000) end,
  ["countdown"] = function(m) return m.engine.days_from_civil(2000, 1, 1) == 10957 end,
  ["calculator"] = function(m) return m.engine.evaluate("1+2×3") == 7 end,
  ["unit-converter"] = function(m) return m.engine.convert(1, "length", "km", "m") == 1000 end,
  ["dice-draw"] = function(m) return m.engine.roll(m.rng.new(1), 2, 6).sum >= 2 end,
  ["daily-poem"] = function(m) return m.engine.daily(m.engine.new(m.poems), 20778) ~= nil end,
}

local names = {}
for app in pairs(B.APPS) do names[#names + 1] = app end
table.sort(names)

for _, app in ipairs(names) do
  T.test("bundle " .. app .. " loads in the sandbox and fits", function()
    for _, strip in ipairs({false, true}) do
      local src = B.bundle(T.root, B.APPS[app], {strip = strip})
      local chunk, err = load(src, "=" .. app .. "/main.lua", "t", T.sandbox_env())
      T.ok(chunk, tostring(err))
      local mods = chunk()
      T.ok(SMOKE[app](mods), app .. " smoke (strip=" .. tostring(strip) .. ")")
      if strip then
        T.ok(#src <= LIMIT - UI_RESERVE, app .. " stripped bundle " .. #src .. " B")
        T.metric(app, "bundle_bytes_stripped", #src, "B (limit 65536 incl. UI)")
      else
        T.metric(app, "bundle_bytes_raw", #src, "B")
      end
    end
  end)
end
