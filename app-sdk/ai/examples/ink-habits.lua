-- ==== 模块 dates ====
local dates = (function()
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
end)()

-- ==== 模块 habits ====
local habits = (function()
-- habits.lua: one habit's check-ins as a day bitmap. h = {name=, goal= days per week (1..7), start= first day
-- number (days since 1970-01-01, local), bits= "0101..." (char k = day start + k - 1)}. A string of '0' / '1'
-- keeps a year in ~365 bytes (one store value holds about five years).
local M = {}

M.MAX_DAYS = 1800

function M.new(name, goal, today)
  return {name = name, goal = goal, start = today, bits = ""}
end

function M.is_on(h, day)
  local k = day - h.start + 1
  return k >= 1 and h.bits:sub(k, k) == "1"
end

-- Sets or clears a day; days before `start` move the start back (a late check-in).
function M.set(h, day, on)
  if day < h.start then
    if not on then return end
    h.bits = string.rep("0", h.start - day) .. h.bits
    h.start = day
  end
  local k = day - h.start + 1
  if k > #h.bits then h.bits = h.bits .. string.rep("0", k - #h.bits) end
  h.bits = h.bits:sub(1, k - 1) .. (on and "1" or "0") .. h.bits:sub(k + 1)
  if #h.bits > M.MAX_DAYS then
    local cut = #h.bits - M.MAX_DAYS
    h.bits, h.start = h.bits:sub(cut + 1), h.start + cut
  end
end

function M.toggle(h, day) M.set(h, day, not M.is_on(h, day)) end

-- Current streak: consecutive days up to today, or up to yesterday while today is still open.
function M.streak(h, today)
  local d = M.is_on(h, today) and today or today - 1
  local n = 0
  while M.is_on(h, d) do n, d = n + 1, d - 1 end
  return n
end

function M.best(h)
  local best = 0
  for run in h.bits:gmatch("1+") do best = math.max(best, #run) end
  return best
end

function M.count(h, from, to)
  local n = 0
  for d = from, to do if M.is_on(h, d) then n = n + 1 end end
  return n
end

-- Monday of the week of `day` (1970-01-01 was a Thursday).
function M.monday(day) return day - (day + 3) % 7 end

function M.week(h, today) return M.count(h, M.monday(today), today) end

function M.total(h) local _, n = h.bits:gsub("1", "") return n end

return M
end)()

-- ==== 界面（K = kit）====
-- ink-habits: 习惯打卡. Pages: today (check boxes, streaks, week progress) -> habit detail (stats + month
-- calendar, tap a past day to fix it) -> form (name from presets or the system keyboard, weekly goal; delete).
-- Dates: local days from bobo.time.now() + tz (engine apps/countdown/engine.lua for calendar math).
local K, H, D = kit, habits, dates
local c, px = K.c, K.px

local PRESETS = {"阅读", "运动", "早睡", "记账", "学习", "写字", "听书", "早起"}
local WEEK = {"一", "二", "三", "四", "五", "六", "日"}
local st = {order = {}, next = 1}
local list = {}   -- id -> habit
local Today, Detail, Form = {}, {}, {}
local day

local function save_habit(id) K.save("h." .. id, list[id]) end
local function save() K.save("st", st) end
local function date_text(d)
  local y, m, dd = D.civil_from_days(d)
  return m .. " 月 " .. dd .. " 日  周" .. WEEK[(d + 3) % 7 + 1]
end

local function paint_box(it, f)
  local h = list[it.hid]
  local on = H.is_on(h, day)
  local b = math.min(it.w, it.h) - px(16)
  local x, y = it.x + (it.w - b) // 2, it.y + (it.h - b) // 2
  if on then
    c.fill(x, y, b, b, "black", px(8))
    c.line(x + b // 5, y + b // 2, x + b * 2 // 5, y + b * 3 // 4, {width = px(5), ink = "white"})
    c.line(x + b * 2 // 5, y + b * 3 // 4, x + b * 4 // 5, y + b // 4, {width = px(5), ink = "white"})
  else
    c.rect(x, y, b, b, {width = px(3), radius = px(8)})
  end
  if f then K.ring(it.x, it.y, it.w, it.h) end
end

local function sub_text(h)
  return "连续 " .. H.streak(h, day) .. " 天 · 本周 " .. H.week(h, day) .. " / " .. h.goal
end

-- Week card: Monday .. Sunday, how many of the habits were done each day, and this week's numbers.
local week_card
local function paint_week(it)
  local n = #st.order
  local mon = H.monday(day)
  local total, best, done = 0, 0, 0
  for _, id in ipairs(st.order) do
    local h = list[id]
    total = total + H.count(h, mon, day)
    best = math.max(best, H.streak(h, day))
    if H.is_on(h, day) then done = done + 1 end
  end
  K.card(it.x, it.y, it.w, it.h, function(bx, by, bw, bh)
    local col = bw // 7
    local bw1 = math.max(px(8), math.min(col - px(12), px(40)))
    local top = by + K.lh.small + px(6)
    local bottom = by + bh - K.lh.small - px(8)
    local hh = bottom - top
    for k = 0, 6 do
      local d = mon + k
      local x = bx + k * col + (col - bw1) // 2
      if d <= day then
        local cnt = 0
        for _, id in ipairs(st.order) do if H.is_on(list[id], d) then cnt = cnt + 1 end end
        c.rect(x, top, bw1, hh, {width = 1, radius = px(6), ink = "dark"})
        local fh = n > 0 and hh * cnt // n or 0
        if fh > 0 then c.fill(x, bottom - fh, bw1, fh, "black", px(6)) end
        c.text(bx + k * col, by, cnt .. "/" .. n, {font = "small", ink = "dark", w = col, align = "center"})
      else
        c.rect(x, top, bw1, hh, {width = 1, radius = px(6), ink = "light"})
      end
      c.text(bx + k * col, bottom + px(6), WEEK[k + 1], {font = "small", bold = d == day, w = col, align = "center",
             ink = d > day and "dark" or "black"})
      if d == day then c.fill(x, bottom + px(6) + K.lh.small, bw1, px(2), "black") end
    end
  end, {{tostring(total), "本周打卡"}, {tostring(best), "最长连续"}, {(n > 0 and done * 100 // n or 0) .. "%", "今天完成"}})
end

Today.title = "习惯打卡"
Today.tools = {{text = "+", on = function() Form.open(nil) end}}
Today.draw = function(p)
  c.text(K.cx, K.top, date_text(day), {font = "title", bold = true, w = K.cw})
  local done = 0
  for _, id in ipairs(st.order) do if H.is_on(list[id], day) then done = done + 1 end end
  c.text(K.cx, K.top, "今天 " .. done .. " / " .. #st.order, {font = "body", ink = "dark", w = K.cw, align = "right"})
  local y = K.top + K.lh.title + px(18)
  if #st.order == 0 then
    -- Empty: a sample check box, what the app does and the first step, in the middle of the page.
    local b = px(72)
    local y0 = y + (K.bottom - y - b - K.lh.title - K.lh.body - K.btn_h - px(96)) // 2
    local bx = K.cx + (K.cw - b) // 2
    c.fill(bx, y0, b, b, "black", px(12))
    c.line(bx + b // 5, y0 + b // 2, bx + b * 2 // 5, y0 + b * 3 // 4, {width = px(7), ink = "white"})
    c.line(bx + b * 2 // 5, y0 + b * 3 // 4, bx + b * 4 // 5, y0 + b // 4, {width = px(7), ink = "white"})
    y0 = y0 + b + px(28)
    c.text(K.cx, y0, "还没有习惯", {font = "title", bold = true, w = K.cw, align = "center"})
    y0 = y0 + K.lh.title + px(12)
    c.text(K.cx, y0, "每天点一下打卡，看连续天数和每周进度", {font = "body", ink = "dark", w = K.cw, align = "center"})
    K.button{id = "add", x = K.cx + K.cw // 4, y = y0 + K.lh.body + px(44), w = K.cw // 2, primary = true, font = "title",
             text = "添加第一个", on = function() Form.open(nil) end}
    return
  end
  local rh = K.row_h + px(6)
  local per = (K.bottom - y) // rh
  if #st.order > per then per = (K.bottom - y - K.btn_h - K.gap) // rh end
  p.first = math.max(1, math.min(p.first or 1, #st.order))
  -- Few habits: taller rows (bigger check boxes) and the week card in the rest of the page.
  week_card = nil
  local card_h = K.bottom - y - #st.order * rh - px(16)
  if #st.order <= per and card_h >= px(170) then
    rh = math.max(rh, math.min(px(88), (K.bottom - y - px(16) - px(240)) // #st.order))
    card_h = K.bottom - y - #st.order * rh - px(16)
    week_card = {x = K.cx, y = K.bottom - card_h, w = K.cw, h = card_h, paint = paint_week}
    paint_week(week_card)
  end
  local box = rh
  local rows = {}
  for i = p.first, math.min(#st.order, p.first + per - 1) do
    local id = st.order[i]
    local h = list[id]
    local it = K.add{id = "check", idx = i, hid = id, x = K.cx, y = y, w = box, h = rh, paint = paint_box, on = function(it)
      H.toggle(list[it.hid], day)
      save_habit(it.hid)
      rows[it.idx].sub = sub_text(list[it.hid])
      K.repaint({it, rows[it.idx], week_card})
    end}
    rows[i] = K.row{id = "habit", idx = i, x = K.cx + box + px(6), w = K.cw - box - px(6), y = y, h = rh, text = h.name,
                    sub = sub_text(h), chevron = true, bold = true, on = function() Detail.open(id) end}
    y = y + rh
  end
  if #st.order > per then
    K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
      {text = "上一页", dim = p.first == 1, on = function() if p.first > 1 then p.first = p.first - per; K.render() end end},
      {text = "下一页", dim = p.first + per > #st.order, on = function()
        if p.first + per <= #st.order then p.first = p.first + per; K.render() end end},
    })
  end
end

-- Detail: stats and a month calendar --------------------------------------------------------------------------------
local cur, month
function Detail.open(id)
  cur = id
  local y, m = D.civil_from_days(day)
  month = {y, m}
  Detail.title = list[id].name
  K.go(Detail)
end
Detail.enter = function(p) p.title = list[cur].name end
local function paint_day(it, f)
  local h = list[cur]
  local on = H.is_on(h, it.d)
  local future = it.d > day
  if on then c.fill(it.x + 2, it.y + 2, it.w - 4, it.h - 4, "black", px(8)) end
  if it.d == day then c.rect(it.x + 2, it.y + 2, it.w - 4, it.h - 4, {width = px(3), radius = px(8)}) end
  local _, _, dd = D.civil_from_days(it.d)
  c.text(it.x, it.y + (it.h - K.lh.body) // 2, tostring(dd), {font = "body", w = it.w, align = "center",
         ink = on and "white" or (future and "dark" or "black")})
  if f then K.ring(it.x, it.y, it.w, it.h, on) end
end
Detail.title = "习惯"
Detail.tools = {{text = "编辑", on = function() Form.open(cur) end}}
Detail.draw = function(p)
  local h = list[cur]
  local y = K.top
  local cw = (K.cw - 3 * K.gap) // 4
  local stats = {{"连续", H.streak(h, day)}, {"最长", H.best(h)}, {"本周", H.week(h, day) .. "/" .. h.goal}, {"总计", H.total(h)}}
  for i, s in ipairs(stats) do
    local x = K.cx + (i - 1) * (cw + K.gap)
    c.text(x, y, tostring(s[2]), {font = "digits", w = cw, align = "center"})
    c.text(x, y + K.lh.digits + px(4), s[1], {font = "small", ink = "dark", w = cw, align = "center"})
  end
  y = y + K.lh.digits + K.lh.small + px(22)
  local first = D.days_from_civil(month[1], month[2], 1)
  local n = D.days_in_month(month[1], month[2])
  local bw = px(96)
  K.button{id = "prev", x = K.cx, y = y, w = bw, text = "上月", on = function()
    month = month[2] == 1 and {month[1] - 1, 12} or {month[1], month[2] - 1}
    K.render()
  end}
  K.label(K.cx + bw, y, K.cw - 2 * bw, K.btn_h, month[1] .. "." .. month[2] .. " · " .. H.count(h, first, first + n - 1) .. " 天",
          "title", true)
  K.button{id = "next", x = K.cx + K.cw - bw, y = y, w = bw, text = "下月", on = function()
    month = month[2] == 12 and {month[1] + 1, 1} or {month[1], month[2] + 1}
    K.render()
  end}
  y = y + K.btn_h + px(14)
  local w = K.cw // 7
  for i, d in ipairs(WEEK) do c.text(K.cx + (i - 1) * w, y, d, {font = "small", ink = "dark", w = w, align = "center"}) end
  y = y + K.lh.small + px(6)
  local lead = (first + 3) % 7
  local rows = (lead + n + 6) // 7
  local ch = math.min(w, (K.bottom - K.lh.small - px(16) - y) // rows)
  for k = 0, n - 1 do
    local pos = lead + k
    K.add{id = "day", idx = k + 1, d = first + k, x = K.cx + (pos % 7) * w, y = y + (pos // 7) * ch, w = w, h = ch,
          paint = paint_day, on = function(it)
            if it.d > day then return end
            H.toggle(list[cur], it.d)
            save_habit(cur)
            K.render()
          end}
  end
  c.text(K.cx, K.bottom - K.lh.small, "点过去的日子可以补打或取消", {font = "small", ink = "dark", w = K.cw, align = "center"})
end

-- Form: new or edit ---------------------------------------------------------------------------------------------------
local draft
function Form.open(id)
  local h = id and list[id]
  draft = {id = id, name = h and h.name or PRESETS[1], goal = h and h.goal or 5}
  Form.title = id and "编辑习惯" or "新习惯"
  K.go(Form)
end
Form.draw = function()
  local y = K.top
  c.text(K.cx, y, "名称", {font = "body", ink = "dark"})
  y = y + K.lh.body + px(8)
  local cols, gap = 4, K.gap
  local w = (K.cw - gap * (cols - 1)) // cols
  for i, name in ipairs(PRESETS) do
    local r, col = (i - 1) // cols, (i - 1) % cols
    K.button{id = "preset", idx = i, x = K.cx + col * (w + gap), y = y + r * (K.btn_h + gap), w = w, text = name,
             sel = draft.name == name, on = function() draft.name = name; K.render() end}
  end
  y = y + 2 * (K.btn_h + gap)
  local custom = true
  for _, name in ipairs(PRESETS) do if name == draft.name then custom = false end end
  K.row{id = "custom", y = y, text = "自己输入", detail = custom and draft.name or "ABC / 123", chevron = true,
        on = function()
          K.ask("习惯名称", custom and draft.name or "", 24, function(ok, v)
            if ok and v ~= "" then draft.name = v end
          end)
        end}
  y = y + K.row_h + px(16)
  y = K.stepper(y, "每周目标", draft.goal .. " 天",
    function() if draft.goal > 1 then draft.goal = draft.goal - 1; K.render() end end,
    function() if draft.goal < 7 then draft.goal = draft.goal + 1; K.render() end end)
  local by = K.bottom - K.btn_h
  local specs = {{id = "save", text = "保存", primary = true, on = function()
    local id = draft.id
    if id then
      list[id].name, list[id].goal = draft.name, draft.goal
    else
      id = tostring(st.next)
      st.next = st.next + 1
      list[id] = H.new(draft.name, draft.goal, day)
      st.order[#st.order + 1] = id
      save()
    end
    save_habit(id)
    K.back()
  end}}
  if draft.id then
    table.insert(specs, 1, {id = "delete", text = "删除", on = function()
      K.dialog{title = "删除“" .. draft.name .. "”？", text = "打卡记录会一起删除。", buttons = {{text = "取消"},
        {text = "删除", primary = true, on = function()
          for i, id in ipairs(st.order) do if id == draft.id then table.remove(st.order, i) end end
          bobo.state.delete("h." .. draft.id)
          list[draft.id] = nil
          save()
          return K.open({Today}, "fast")
        end}}}
    end})
  end
  K.buttons(K.cx, by, K.cw, K.btn_h, specs)
end

local function help_page()
  return K.help("帮助", {
    "点左边的方块打卡，再点一次取消。点名称看这个习惯的月历和统计。",
    "月历里点过去的日子可以补打卡或取消；今天的格子线更粗。“本周”从周一算起，和每周目标对照。",
    "名称可以从常用里选，也可以用系统键盘输入（目前只能输入 ABC 和数字）。",
    "日期来自设备时钟。时钟没有校准时无法打卡。",
    K.KEYS,
  })
end
Today.tools[2] = {text = "?", on = function() K.go(help_page()) end}

local Clock = {title = "习惯打卡", draw = function()
  c.text(K.cx, K.top + px(60), "设备时钟还没有校准", {font = "title", bold = true, w = K.cw, align = "center"})
  c.text(K.cx, K.top + px(110), "连上网络同步时间后再来打卡。", {font = "body", w = K.cw, align = "center"})
end}

return {
  start = function()
    day = K.today()
    if not day then return K.open({Clock}) end
    st = K.load("st") or st
    for _, id in ipairs(st.order) do list[id] = K.load("h." .. id) end
    K.open({Today})
  end,
  event = function(e)
    -- A new day while the app is open: the list follows the clock.
    if e.type == "redraw" or e.type == "resume" then day = K.today() or day end
    K.event(e)
  end,
  stop = function() end,
}
