-- Tests for focus-timer/engine.lua (host only, deterministic clock values).
local T = ...
local E = T.load("apps/focus-timer/engine.lua")
local APP = "focus-timer"
local TZ = 8 * 3600
local T0 = 1795228101 -- 2026-11-21 10:28:21 +08:00

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("settings default and clamp", function()
  local s = E.settings({focus = 500, short = 0, every = 1, long = "x", auto = true})
  T.eq(s.focus, 120)
  T.eq(s.short, 1)
  T.eq(s.every, 2)
  T.eq(s.long, 15)
  T.eq(s.auto, true)
  T.same(E.settings(), E.DEFAULTS)
end)

T.test("a focus round: start, remaining, end, count", function()
  local st = E.new()
  T.eq(E.remaining(st, T0), 1500)
  T.ok(E.start(st, T0))
  T.eq(E.start(st, T0), false)
  T.eq(E.remaining(st, T0 + 59), 1441)
  T.eq(E.minutes(st, T0 + 59), 25) -- 24:01 left reads 25
  T.eq(E.tick(st, T0 + 1499, TZ), nil)
  T.eq(E.next_alarm(st), T0 + 1500)
  local ev = E.tick(st, T0 + 1500, TZ)
  T.eq(ev.ended, "focus")
  T.eq(ev.next, "short")
  T.eq(ev.late, false)
  T.eq(st.phase, "idle")
  T.eq(st.timed, "short")
  T.eq(st.rounds, 1)
  T.eq(E.today_count(st, (T0 + TZ) // 86400), 1)
  T.eq(E.next_alarm(st), nil)
end)

T.test("long break after every 4th focus, then the cycle restarts", function()
  local st = E.new()
  local now = T0
  local seen = {}
  for _ = 1, 10 do
    E.start(st, now)
    now = st.ends
    local ev = E.tick(st, now, TZ)
    seen[#seen + 1] = ev.ended
  end
  T.eq(table.concat(seen, ","), "focus,short,focus,short,focus,short,focus,long,focus,short")
  T.eq(st.rounds, 1)
end)

T.test("pause / resume keep the remaining time", function()
  local st = E.new()
  E.start(st, T0)
  T.ok(E.pause(st, T0 + 600))
  T.eq(E.remaining(st, T0 + 9999), 900)
  T.eq(E.tick(st, T0 + 9999, TZ), nil, "paused phases never end")
  T.ok(E.resume(st, T0 + 5000))
  T.eq(st.ends, T0 + 5900)
  T.eq(E.resume(st, T0 + 5000), false)
end)

T.test("late end (device asleep): counted, no auto chain", function()
  local st = E.new({auto = true})
  E.start(st, T0)
  local ev = E.tick(st, T0 + 1500 + 3600, TZ)
  T.eq(ev.late, true)
  T.eq(st.phase, "idle")
  T.eq(st.rounds, 1)
end)

T.test("auto start chains from the real end time", function()
  local st = E.new({auto = true})
  E.start(st, T0)
  local ev = E.tick(st, T0 + 1505, TZ)
  T.eq(ev.late, false)
  T.eq(st.phase, "short")
  T.eq(st.ends, T0 + 1500 + 300)
end)

T.test("the day is the one the phase ended in (local time)", function()
  -- focus ending 23:50 local, settled after midnight
  local local_midnight = ((T0 + TZ) // 86400 + 1) * 86400 - TZ
  local st = E.new()
  E.start(st, local_midnight - 600 - 1500)
  local ev = E.tick(st, local_midnight + 7200, TZ)
  local day = (local_midnight - 1 + TZ) // 86400
  T.eq(ev.day, day)
  T.eq(E.today_count(st, day), 1)
  T.eq(E.today_count(st, day + 1), 0)
end)

T.test("skip: focus -> short break uncounted, break -> focus, idle focus -> no-op", function()
  local st = E.new()
  T.eq(E.skip(st, T0), false)
  E.start(st, T0)
  T.ok(E.skip(st, T0 + 10))
  T.eq(st.timed, "short")
  T.eq(st.rounds, 0)
  T.ok(E.skip(st, T0 + 20))
  T.eq(st.timed, "focus")
  -- paused focus can be skipped too
  E.start(st, T0 + 30)
  E.pause(st, T0 + 40)
  T.ok(E.skip(st, T0 + 50))
  T.eq(st.phase, "idle")
  T.eq(st.timed, "short")
end)

T.test("stop resets the cycle", function()
  local st = E.new()
  E.start(st, T0)
  E.tick(st, T0 + 1500, TZ)
  E.stop(st)
  T.eq(st.phase, "idle")
  T.eq(st.timed, "focus")
  T.eq(st.rounds, 0)
end)

T.test("week chart and pruning", function()
  local st = E.new()
  local today = 20778
  for k = 0, 40 do st.days[today - k] = k % 3 end
  T.same(E.week(st, today), {6 % 3, 5 % 3, 4 % 3, 3 % 3, 2 % 3, 1 % 3, 0})
  E.prune(st, today)
  local n = 0
  for d in pairs(st.days) do
    n = n + 1
    T.ok(d > today - E.KEEP_DAYS)
  end
  T.eq(n, E.KEEP_DAYS)
end)

T.test("encode / decode: running, paused, history", function()
  local st = E.new({focus = 50, every = 3})
  E.start(st, T0)
  E.tick(st, T0 + 3000, TZ)
  E.start(st, T0 + 3100)
  local s = E.encode(st)
  T.ok(#s < 120, "size " .. #s)
  local back = assert(E.decode(s))
  T.eq(back.phase, "short")
  T.eq(back.ends, st.ends)
  T.eq(back.settings.focus, 50)
  T.eq(back.settings.every, 3)
  T.same(back.days, st.days)
  E.pause(st, T0 + 3200)
  back = assert(E.decode(E.encode(st)))
  T.eq(back.phase, "paused")
  T.eq(back.left, st.left)
  T.eq(E.decode("ftv1;idle;idle;0;0;0;25,5,15,4,0;"), nil)
  T.eq(E.decode("nope"), nil)
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
end)
