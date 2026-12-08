-- Tests for countdown/engine.lua (host only, deterministic).
local T = ...
local E = T.load("apps/countdown/engine.lua")
local APP = "countdown"

local function day(s) return E.days_from_civil(E.parse_date(s)) end

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("known day numbers and weekdays", function()
  T.eq(E.days_from_civil(1970, 1, 1), 0)
  T.eq(E.days_from_civil(2000, 1, 1), 10957)
  T.eq(E.days_from_civil(2020, 1, 1), 18262)
  T.eq(E.days_from_civil(1969, 12, 31), -1)
  T.eq(E.days_from_civil(2026, 11, 21), 20778)
  T.eq(E.weekday(0), 4) -- Thursday
  T.eq(E.weekday(20778), 6) -- 2026-11-21 is a Saturday
  T.eq(E.weekday(E.days_from_civil(2000, 1, 1)), 6) -- Saturday
end)

T.test("leap years", function()
  T.eq(E.is_leap(1900), false)
  T.eq(E.is_leap(2000), true)
  T.eq(E.is_leap(2024), true)
  T.eq(E.is_leap(2026), false)
  T.eq(E.days_in_month(2024, 2), 29)
  T.eq(E.days_in_month(2100, 2), 28)
end)

T.test("civil <-> days round trip over +-2700 years", function()
  for z = -1000000, 1000000, 997 do
    local y, m, d = E.civil_from_days(z)
    T.ok(m >= 1 and m <= 12 and d >= 1 and d <= E.days_in_month(y, m), "valid date for " .. z)
    T.eq(E.days_from_civil(y, m, d), z)
  end
end)

T.test("consecutive days step correctly through 2023-2025", function()
  local z0, z1 = E.days_from_civil(2023, 1, 1), E.days_from_civil(2025, 12, 31)
  local py, pm, pd = E.civil_from_days(z0)
  for z = z0 + 1, z1 do
    local y, m, d = E.civil_from_days(z)
    if d == pd + 1 then
      T.ok(y == py and m == pm)
    else
      T.eq(d, 1)
      T.eq(pd, E.days_in_month(py, pm))
    end
    py, pm, pd = y, m, d
  end
end)

T.test("today from UTC time and time zone; unset clock", function()
  local t = 1795228101 -- 2026-11-21 02:28:21 UTC
  T.eq(E.today(t, 8 * 3600), 20778)
  T.eq(E.today(t, -10 * 3600), 20777)
  T.eq(E.today(t, 0), 20778)
  T.eq(E.today(0, 28800), nil)
  T.eq(E.today(nil, 0), nil)
end)

T.test("date parsing and validation", function()
  T.same({E.parse_date("2024-02-29")}, {2024, 2, 29})
  T.eq(E.parse_date("2023-02-29"), nil)
  T.eq(E.parse_date("2023-13-01"), nil)
  T.eq(E.parse_date("2023-1-01"), nil)
  T.eq(E.format_date(7, 3, 9), "0007-03-09")
end)

T.test("once events: until, today, since", function()
  local today = day("2026-11-21")
  local st = E.status({date = "2027-01-01"}, today)
  T.eq(st.kind, "until")
  T.eq(st.days, 41)
  T.eq(E.status({date = "2026-11-21"}, today).kind, "today")
  st = E.status({date = "2026-11-01"}, today)
  T.eq(st.kind, "since")
  T.eq(st.days, 20)
end)

T.test("yearly: next occurrence, anniversary number, Feb 29", function()
  local today = day("2026-11-21")
  local st = E.status({date = "1990-03-15", rep = "yearly"}, today)
  T.eq(st.target, day("2027-03-15"))
  T.eq(st.nth, 37)
  st = E.status({date = "1990-11-21", rep = "yearly"}, today)
  T.eq(st.kind, "today")
  T.eq(st.nth, 36)
  -- leap-day birthday: Feb 28 in common years, Feb 29 in leap years
  T.eq(E.next_yearly(2, 29, day("2027-01-10")), day("2027-02-28"))
  T.eq(E.next_yearly(2, 29, day("2027-03-01")), day("2028-02-29"))
  -- a future yearly event counts down to its first date
  st = E.status({date = "2030-05-01", rep = "yearly"}, today)
  T.eq(st.target, day("2030-05-01"))
end)

T.test("monthly: clamps to the month end", function()
  T.eq(E.next_monthly(31, day("2026-11-21")), day("2026-11-30"))
  T.eq(E.next_monthly(31, day("2027-02-01")), day("2027-02-28"))
  T.eq(E.next_monthly(15, day("2026-12-16")), day("2027-01-15"))
  local st = E.status({date = "2026-01-10", rep = "monthly"}, day("2026-11-21"))
  T.eq(st.target, day("2026-12-10"))
  T.eq(st.days, 19)
end)

T.test("count-up mode: day 1 is the start date", function()
  local st = E.status({date = "2026-11-21", mode = "up"}, day("2026-11-21"))
  T.eq(st.kind, "since")
  T.eq(st.count, 1)
  st = E.status({date = "2025-11-21", mode = "up"}, day("2026-11-21"))
  T.eq(st.count, 366)
  st = E.status({date = "2026-12-01", mode = "up"}, day("2026-11-21"))
  T.eq(st.kind, "until")
end)

T.test("list order: pinned, upcoming by date, then past", function()
  local today = day("2026-11-21")
  local evs = {
    {id = "a", title = "过去", date = "2026-10-01"},
    {id = "b", title = "元旦", date = "2027-01-01"},
    {id = "c", title = "置顶", date = "2027-06-01", pin = true},
    {id = "d", title = "生日", date = "2000-12-01", rep = "yearly"},
    {id = "e", title = "更早", date = "2026-01-01"},
  }
  local rows = E.sorted(evs, today)
  local ids = {}
  for k, r in ipairs(rows) do ids[k] = r.ev.id end
  T.eq(table.concat(ids), "cdbae")
end)

T.test("records: encode / decode / validation", function()
  local ev = {id = "k3", title = "考研 | 加油", date = "2026-12-20", rep = "once", mode = "down", pin = true}
  local s = assert(E.encode(ev))
  T.ok(#s < 120)
  local back = assert(E.decode("k3", s))
  T.same(back, ev)
  T.eq(E.key(ev), "ev.k3")
  T.eq((E.encode({id = "x", title = string.rep("字", 25), date = "2026-01-01"})), nil)
  T.eq(select(2, E.encode({id = "x", title = "a", date = "2026-02-30"})), "bad date")
  T.eq(select(2, E.encode({id = "X!", title = "a", date = "2026-02-01"})), "bad id")
  T.eq(select(2, E.encode({id = "x", title = "a", date = "2026-02-01", rep = "weekly"})), "bad repeat")
  T.eq(select(2, E.encode({id = "x", title = "a\nb", date = "2026-02-01"})), "control characters in title")
  T.eq(E.decode("x", "junk"), nil)
  T.eq(E.new_id(0), "a")
  T.eq(E.new_id(25), "z")
  T.eq(E.new_id(26), "10")
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
  local evs = {}
  for k = 1, E.MAX_EVENTS do
    evs[k] = {id = E.new_id(k), title = "事件" .. k, date = E.format_date(2026 + k % 3, k % 12 + 1, k % 28 + 1),
      rep = ({"once", "yearly", "monthly"})[k % 3 + 1]}
  end
  local m = T.measure(E.sorted, evs, day("2026-11-21"))
  T.metric(APP, "sort_50_instr", m.instr, "VM instr")
end)
