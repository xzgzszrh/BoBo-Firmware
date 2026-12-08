-- Tests for ink-timer/src/clock.lua (host only).
local T = ...
local C = T.load("apps/ink-timer/src/clock.lua")

T.test("static check", function()
  local bad = T.static_check("apps/ink-timer/src/clock.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("countdown runs, pauses and resumes on end times", function()
  local t = C.countdown(300)
  T.eq(C.cd_left(t, 1000), 300)
  C.cd_start(t, 1000)
  T.eq(C.cd_left(t, 1100), 200)
  C.cd_pause(t, 1100)
  T.eq(C.cd_left(t, 5000), 200, "paused time does not run")
  C.cd_start(t, 5000)
  T.eq(C.cd_left(t, 5150), 50)
  T.eq(C.cd_left(t, 9999), 0, "never negative")
  C.cd_reset(t)
  T.eq(C.cd_left(t, 9999), 300)
  T.eq(t.ends, nil)
end)

T.test("stopwatch keeps elapsed time and laps", function()
  local s = C.stopwatch()
  C.sw_start(s, 100)
  C.sw_lap(s, 130)
  C.sw_pause(s, 150)
  T.eq(C.sw_elapsed(s, 999), 50)
  C.sw_start(s, 1000)
  C.sw_lap(s, 1020)
  T.same(s.laps, {{70, 40}, {30, 30}})
  for k = 1, 25 do C.sw_lap(s, 1020 + k) end
  T.eq(#s.laps, 20)
  C.sw_reset(s)
  T.eq(C.sw_elapsed(s, 5000), 0)
end)

T.test("formats", function()
  T.eq(C.mmss(0), "00:00")
  T.eq(C.mmss(1500), "25:00")
  T.eq(C.hms(3725), "1:02:05")
  T.eq(C.hms(59), "00:59")
end)

T.test("countdown face changes once a minute, then every second", function()
  local text, unit, wait = C.cd_face(1500)
  T.eq(text, "25"); T.eq(unit, "分钟"); T.eq(wait, 60)
  text, _, wait = C.cd_face(1441)
  T.eq(text, "25"); T.eq(wait, 1)
  text, _, wait = C.cd_face(1440)
  T.eq(text, "24"); T.eq(wait, 60)
  text, _, wait = C.cd_face(100)
  T.eq(text, "2"); T.eq(wait, 40, "switch to seconds at one minute left")
  text, unit, wait = C.cd_face(60)
  T.eq(text, "01:00"); T.eq(unit, ""); T.eq(wait, 1)
  -- Walking the face from 30 minutes down never skips a change and never waits past one.
  local left, changes = 1800, 0
  while left > 0 do
    local t1, _, w = C.cd_face(left)
    T.ok(w >= 1 and w <= 60)
    local t2 = C.cd_face(left - w)
    if left - w > 0 then T.ok(t1 ~= t2, "text changes after the wait at " .. left) end
    left = left - w
    changes = changes + 1
  end
  T.eq(changes, 29 + 60, "29 minute steps, then 60 seconds")
end)
