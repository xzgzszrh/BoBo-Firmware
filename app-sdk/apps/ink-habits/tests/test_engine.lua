-- Tests for ink-habits/src/habits.lua (host only).
local T = ...
local H = T.load("apps/ink-habits/src/habits.lua")
local D = T.load("apps/countdown/engine.lua")

T.test("static check", function()
  local bad = T.static_check("apps/ink-habits/src/habits.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

local today = D.days_from_civil(2026, 11, 21) -- a Saturday

T.test("set / toggle / late check-in before the start", function()
  local h = H.new("read", 5, today)
  H.set(h, today, true)
  T.ok(H.is_on(h, today))
  H.toggle(h, today)
  T.ok(not H.is_on(h, today))
  H.set(h, today - 3, true)
  T.eq(h.start, today - 3)
  T.ok(H.is_on(h, today - 3))
  T.ok(not H.is_on(h, today - 4))
  H.set(h, today - 10, false)
  T.eq(h.start, today - 3, "clearing before the start changes nothing")
  T.eq(H.total(h), 1)
end)

T.test("streaks count up to today or yesterday", function()
  local h = H.new("run", 3, today - 20)
  for d = today - 5, today - 1 do H.set(h, d, true) end
  T.eq(H.streak(h, today), 5, "today still open")
  H.set(h, today, true)
  T.eq(H.streak(h, today), 6)
  H.set(h, today - 3, false)
  T.eq(H.streak(h, today), 3)
  for d = today - 15, today - 8 do H.set(h, d, true) end
  T.eq(H.best(h), 8)
  T.eq(H.streak(h, today + 2), 0, "a missed day breaks it")
end)

T.test("weeks start on Monday", function()
  T.eq(D.weekday(H.monday(today)), 1)
  T.eq(H.monday(H.monday(today)), H.monday(today))
  T.eq(today - H.monday(today), 5)
  local h = H.new("x", 7, today - 30)
  for d = today - 9, today do H.set(h, d, true) end
  T.eq(H.week(h, today), 6)
  T.eq(H.count(h, today - 30, today), 10)
end)

T.test("history is capped", function()
  local h = H.new("x", 7, today)
  H.set(h, today + H.MAX_DAYS + 99, true)
  T.eq(#h.bits, H.MAX_DAYS)
  T.ok(H.is_on(h, today + H.MAX_DAYS + 99))
  T.eq(h.start, today + 100)
end)
