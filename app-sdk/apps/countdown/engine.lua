-- countdown/engine.lua -- 倒数日: civil date math and event rules (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. The host gives
-- the time (UTC seconds) and the time zone offset; nothing here reads a clock.
--
-- Day numbers count days since 1970-01-01 (proleptic Gregorian, any sign),
-- using Howard Hinnant's days_from_civil / civil_from_days algorithms.
--
-- Event: {id, title, date = "YYYY-MM-DD", rep = "once"|"yearly"|"monthly",
--         mode = "down" (days until) | "up" (days since / 第 N 天), pin = bool}
-- Yearly on 02-29 falls on 02-28 in common years; monthly on the 29th..31st
-- falls on the month's last day when the month is shorter.

local M = {}

local MDAYS = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}

function M.is_leap(y)
  return (y % 4 == 0 and y % 100 ~= 0) or y % 400 == 0
end

function M.days_in_month(y, m)
  if m == 2 and M.is_leap(y) then return 29 end
  return MDAYS[m]
end

function M.days_from_civil(y, m, d)
  if m <= 2 then y = y - 1 end
  local era = y // 400
  local yoe = y - era * 400
  local mp = (m + 9) % 12
  local doy = (153 * mp + 2) // 5 + d - 1
  local doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
  return era * 146097 + doe - 719468
end

function M.civil_from_days(z)
  z = z + 719468
  local era = z // 146097
  local doe = z - era * 146097
  local yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
  local y = yoe + era * 400
  local doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
  local mp = (5 * doy + 2) // 153
  local d = doy - (153 * mp + 2) // 5 + 1
  local m = mp < 10 and mp + 3 or mp - 9
  if m <= 2 then y = y + 1 end
  return y, m, d
end

-- 0 = Sunday ... 6 = Saturday (1970-01-01 was a Thursday).
function M.weekday(z) return (z + 4) % 7 end

-- Local day number for a UTC time; nil while the clock was never set.
function M.today(epoch, tz_offset)
  if type(epoch) ~= "number" or epoch <= 0 then return nil end
  return (epoch + (tz_offset or 0)) // 86400
end

function M.valid(y, m, d)
  return math.type(y) == "integer" and math.type(m) == "integer" and math.type(d) == "integer"
    and y >= 1 and y <= 9999 and m >= 1 and m <= 12 and d >= 1 and d <= M.days_in_month(y, m)
end

function M.parse_date(s)
  if type(s) ~= "string" then return nil end
  local y, m, d = s:match("^(%d%d%d%d)%-(%d%d)%-(%d%d)$")
  if not y then return nil end
  y, m, d = math.tointeger(tonumber(y)), math.tointeger(tonumber(m)), math.tointeger(tonumber(d))
  if not M.valid(y, m, d) then return nil end
  return y, m, d
end

function M.format_date(y, m, d) return string.format("%04d-%02d-%02d", y, m, d) end

-- Day number of month m, day d in year y, clamped to the month's last day.
local function clamped(y, m, d)
  local dim = M.days_in_month(y, m)
  return M.days_from_civil(y, m, d > dim and dim or d)
end

-- Next occurrence (>= today) of a yearly or monthly date.
function M.next_yearly(m, d, today)
  local y = M.civil_from_days(today)
  local z = clamped(y, m, d)
  if z < today then z = clamped(y + 1, m, d) end
  return z
end

function M.next_monthly(d, today)
  local y, m = M.civil_from_days(today)
  local z = clamped(y, m, d)
  if z < today then
    m = m + 1
    if m > 12 then y, m = y + 1, 1 end
    z = clamped(y, m, d)
  end
  return z
end

-- What to show for an event today:
-- {kind = "until"|"today"|"since", days = n >= 0, target = day number,
--  nth = n-th anniversary / year (yearly), count = 第 N 天 (mode "up")}
function M.status(ev, today)
  local y, m, d = M.parse_date(ev.date)
  if not y then return nil, "bad date" end
  local base = M.days_from_civil(y, m, d)
  local target = base
  local rep = ev.rep or "once"
  if rep == "yearly" and today > base then
    target = M.next_yearly(m, d, today)
  elseif rep == "monthly" and today > base then
    target = M.next_monthly(d, today)
  end
  local r = {target = target}
  if ev.mode == "up" then
    -- counting days since the start date; day 1 is the date itself
    if today < base then
      r.kind, r.days = "until", base - today
    else
      r.kind, r.days, r.count = "since", today - base, today - base + 1
    end
    return r
  end
  local diff = target - today
  if diff > 0 then
    r.kind, r.days = "until", diff
  elseif diff == 0 then
    r.kind, r.days = "today", 0
  else
    r.kind, r.days = "since", -diff
  end
  if rep == "yearly" then r.nth = (M.civil_from_days(target)) - y end
  return r
end

-- Sort for the list: pinned first; then upcoming / today by nearest date;
-- then past one-off events, most recent first.
function M.sorted(events, today)
  local rows = {}
  for _, ev in ipairs(events) do
    local st = M.status(ev, today)
    if st then rows[#rows + 1] = {ev = ev, st = st} end
  end
  local function rank(r)
    if r.st.kind == "since" and r.ev.mode ~= "up" then return 1 end
    return 0
  end
  table.sort(rows, function(a, b)
    local pa, pb = a.ev.pin and 0 or 1, b.ev.pin and 0 or 1
    if pa ~= pb then return pa < pb end
    local ra, rb = rank(a), rank(b)
    if ra ~= rb then return ra < rb end
    if ra == 0 then
      if a.st.target ~= b.st.target then return a.st.target < b.st.target end
    else
      if a.st.target ~= b.st.target then return a.st.target > b.st.target end
    end
    return tostring(a.ev.id) < tostring(b.ev.id)
  end)
  return rows
end

-- ------------------------------------------------------------- storage --
-- One app.<id> key per event ("ev.<id>"), plus "order" (comma-separated ids):
-- each value stays far below the 2048 B limit and members merge cleanly.

M.MAX_TITLE = 24 -- characters
M.MAX_EVENTS = 50

function M.check(ev)
  if type(ev.id) ~= "string" or not ev.id:match("^[a-z0-9][a-z0-9_-]*$") or #ev.id > 40 then
    return false, "bad id"
  end
  if type(ev.title) ~= "string" or ev.title == "" then return false, "empty title" end
  local len = utf8.len(ev.title)
  if not len then return false, "title is not UTF-8" end
  if len > M.MAX_TITLE then return false, "title too long" end
  if ev.title:find("[%c]") then return false, "control characters in title" end
  if not M.parse_date(ev.date) then return false, "bad date" end
  local rep = ev.rep or "once"
  if rep ~= "once" and rep ~= "yearly" and rep ~= "monthly" then return false, "bad repeat" end
  local mode = ev.mode or "down"
  if mode ~= "down" and mode ~= "up" then return false, "bad mode" end
  return true
end

function M.key(ev) return "ev." .. ev.id end

function M.encode(ev)
  local ok, err = M.check(ev)
  if not ok then return nil, err end
  return string.format("cdv1|%s|%s|%s|%d|%s", ev.date, ev.rep or "once", ev.mode or "down",
    ev.pin and 1 or 0, ev.title)
end

function M.decode(id, s)
  if type(s) ~= "string" then return nil, "bad record" end
  local date, rep, mode, pin, title = s:match("^cdv1|([%d%-]+)|(%a+)|(%a+)|([01])|(.+)$")
  if not date then return nil, "bad record" end
  local ev = {id = id, date = date, rep = rep, mode = mode, pin = pin == "1", title = title}
  local ok, err = M.check(ev)
  if not ok then return nil, err end
  return ev
end

-- Short ids from a counter: base-36 ("a", "b", ... "10", ...).
function M.new_id(n)
  local digits, s = "0123456789abcdefghijklmnopqrstuvwxyz", ""
  n = n + 10 -- start at "a"
  repeat
    local r = n % 36
    s = digits:sub(r + 1, r + 1) .. s
    n = n // 36
  until n == 0
  return s
end

return M
