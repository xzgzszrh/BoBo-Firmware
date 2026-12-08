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

-- ==== 模块 ledger ====
local ledger = (function()
-- ledger.lua: entries of one month and their sums. Entry = {d = local day number, a = amount in cents (> 0),
-- k = 0 spending / 1 income, c = category index, n = note}. A month is stored as text "d,a,k,c,note;..." split into
-- chunks under the store's 2048-byte value limit.
local M = {}

M.CHUNK = 1900

-- "12.5" / "12.50" / "12" -> 1250; nil when not a positive amount with at most two decimals.
function M.cents(text)
  local w, f = text:match("^(%d+)%.?(%d?%d?)$")
  if not w or #w > 9 then return nil end
  local v = tonumber(w) * 100 + (f == "" and 0 or tonumber(f) * (#f == 1 and 10 or 1))
  return v > 0 and v or nil
end

function M.money(c) return string.format("%d.%02d", c // 100, c % 100) end

function M.encode_entry(e)
  return e.d .. "," .. e.a .. "," .. e.k .. "," .. e.c .. "," .. e.n:gsub("[;,]", " ")
end

function M.chunks(list)
  local out, cur = {}, {}
  local size = 0
  for _, e in ipairs(list) do
    local s = M.encode_entry(e)
    if size + #s + 1 > M.CHUNK and #cur > 0 then
      out[#out + 1] = table.concat(cur, ";")
      cur, size = {}, 0
    end
    cur[#cur + 1] = s
    size = size + #s + 1
  end
  if #cur > 0 then out[#out + 1] = table.concat(cur, ";") end
  return out
end

function M.decode(chunks)
  local list = {}
  for _, s in ipairs(chunks) do
    for d, a, k, c, n in s:gmatch("(%-?%d+),(%d+),(%d),(%d+),([^;]*)") do
      list[#list + 1] = {d = tonumber(d), a = tonumber(a), k = tonumber(k), c = tonumber(c), n = n}
    end
  end
  return list
end

-- Newest day first; entries of one day keep their order of entry (newest first).
function M.sort(list)
  for i, e in ipairs(list) do e.i = i end
  table.sort(list, function(x, y)
    if x.d ~= y.d then return x.d > y.d end
    return x.i > y.i
  end)
  for _, e in ipairs(list) do e.i = nil end
  return list
end

-- Spending, income, spending per category (index -> cents), categories by spending (largest first).
function M.totals(list)
  local out, inc, by = 0, 0, {}
  for _, e in ipairs(list) do
    if e.k == 0 then
      out = out + e.a
      by[e.c] = (by[e.c] or 0) + e.a
    else
      inc = inc + e.a
    end
  end
  local order = {}
  for c in pairs(by) do order[#order + 1] = c end
  table.sort(order, function(x, y) return by[x] > by[y] or (by[x] == by[y] and x < y) end)
  return out, inc, by, order
end

return M
end)()

-- ==== 界面（K = kit）====
-- ink-ledger: 记账本. Pages: month (totals, spending by category, entries; previous / next month) -> entry form
-- (spending / income, amount keypad, category, day, note; edit and delete). Months are stored as text chunks
-- "m.YYYYMM.<n>" (ledger.lua), so a month with hundreds of entries stays under the store's per-value limit.
local K, L, D = kit, ledger, dates
local c, px = K.c, K.px

local CATS = {[0] = {"买菜", "交通", "网购", "居住", "休闲", "体检", "学习", "其他"}, [1] = {"工资", "外快", "报销", "其他"}}
local WEEK = {"一", "二", "三", "四", "五", "六", "日"}
local Month, Form = {}, {}
local day, ym, entries

local function key(y, m) return string.format("m.%04d%02d.", y, m) end
local function load_month()
  local chunks = {}
  for i = 1, 64 do
    local s = bobo.state.get(key(ym[1], ym[2]) .. i)
    if not s then break end
    chunks[i] = s
  end
  entries = L.sort(L.decode(chunks))
end
local function save_month()
  local prefix = key(ym[1], ym[2])
  for _, k in ipairs(bobo.state.keys(prefix)) do bobo.state.delete(k) end
  for i, s in ipairs(L.chunks(entries)) do bobo.state.set(prefix .. i, s) end
end
local function short_date(d)
  local _, m, dd = D.civil_from_days(d)
  return m .. "." .. dd .. "  周" .. WEEK[(d + 3) % 7 + 1]
end

-- Day-by-day spending of the shown month as bars, with the biggest day, the daily average and the days with entries.
local function day_chart(x, y, w, h)
  local first = D.days_from_civil(ym[1], ym[2], 1)
  local nd = D.days_in_month(ym[1], ym[2])
  local per, mx, out, ndays = {}, 0, 0, 0
  for _, e in ipairs(entries) do
    local i = e.d - first + 1
    if i >= 1 and i <= nd and e.k == 0 then
      if not per[i] then ndays = ndays + 1 end
      per[i] = (per[i] or 0) + e.a
      mx, out = math.max(mx, per[i]), out + e.a
    end
  end
  local upto = (day >= first and day < first + nd) and day - first + 1 or nd
  K.card(x, y, w, h, function(bx, by, bw, bh)
    c.text(bx, by, "每日支出", {font = "small", ink = "dark"})
    local col = bw // nd
    local x0 = bx + (bw - col * nd) // 2
    local base = by + bh - K.lh.small - px(6)
    local top = by + K.lh.small + px(8)
    local bw1 = math.max(2, col - math.max(1, col // 5))
    c.fill(x0, base, col * nd, 1, "black")
    for i = 1, nd do
      local bx1 = x0 + (i - 1) * col + (col - bw1) // 2
      local v = per[i]
      if v and mx > 0 then
        local hh = math.max(px(3), (base - top) * v // mx)
        c.fill(bx1, base - hh, bw1, hh, "black")
      end
      if i == upto and first + i - 1 == day then c.fill(bx1, base + px(2), bw1, px(3), "black") end
    end
    for _, i in ipairs({1, 10, 20, nd}) do
      c.text(x0 + (i - 2) * col, base + px(5), tostring(i), {font = "small", ink = "dark", w = col * 3, align = "center"})
    end
  end, {{L.money(mx), "最多一天"}, {L.money(out // upto), "日均"}, {tostring(ndays), "记账天数"}})
end

Month.title = "记账本"
Month.tools = {{text = "+", on = function() Form.open(nil) end}}
Month.draw = function(p)
  local y = K.top
  local bw = px(96)
  K.button{id = "prev", x = K.cx, y = y, w = bw, text = "上月", on = function()
    ym = ym[2] == 1 and {ym[1] - 1, 12} or {ym[1], ym[2] - 1}
    load_month(); p.first = 1; K.render()
  end}
  K.label(K.cx + bw, y, K.cw - 2 * bw, K.btn_h, ym[1] .. " 年 " .. ym[2] .. " 月", "title", true)
  K.button{id = "next", x = K.cx + K.cw - bw, y = y, w = bw, text = "下月", on = function()
    ym = ym[2] == 12 and {ym[1] + 1, 1} or {ym[1], ym[2] + 1}
    load_month(); p.first = 1; K.render()
  end}
  y = y + K.btn_h + px(16)
  local out, inc, by, order = L.totals(entries)
  -- The list gets a row for every entry; height left over makes the totals bigger, shows up to five categories and
  -- a day-by-day chart of the month's spending.
  local third = K.cw // 3
  local vals = {L.money(out), L.money(inc), (inc < out and "-" or "") .. L.money(math.abs(inc - out))}
  local tf = K.num_font(K.lh.digits, third - px(10), vals)
  local ncat, cat_h = math.min(3, #order), K.lh.body + px(8)
  local spare = 0
  if #entries > 0 then
    spare = K.bottom - y - (K.lh.small + px(4) + K.lh[tf] + px(14) + ncat * cat_h + px(16)) - #entries * K.row_h
  end
  if spare > px(220) and K.num_font(K.lh.digits_large, third - px(10), vals) == "digits_large" then
    spare, tf = spare - (K.lh.digits_large - K.lh[tf]), "digits_large"
  end
  if spare > px(220) and #order > ncat then
    local more = math.min(#order, 5) - ncat
    ncat, spare = ncat + more, spare - more * cat_h
  end
  for i, label in ipairs({"支出", "收入", "结余"}) do
    c.text(K.cx + (i - 1) * third, y, label, {font = "small", ink = "dark"})
  end
  y = y + K.lh.small + px(4)
  for i, v in ipairs(vals) do c.text(K.cx + (i - 1) * third, y, v, {font = tf, w = third - px(10)}) end
  y = y + K.lh[tf] + px(14)
  -- Spending by category: the largest ones as bars.
  local lw = c.measure("其他", "body") + px(12)
  local aw = c.measure("00000.00", "body") + px(8)
  for k = 1, ncat do
    local cat = order[k]
    local w = (K.cw - lw - aw) * by[cat] // out
    c.text(K.cx, y, CATS[0][cat], {font = "body"})
    c.fill(K.cx + lw, y + px(4), math.max(w, px(4)), K.lh.body - px(8), "dark")
    c.text(K.cx + K.cw - aw, y, L.money(by[cat]), {font = "body", w = aw, align = "right"})
    y = y + K.lh.body + px(8)
  end
  if out > 0 and spare >= px(150) then
    local h = spare - px(14)
    day_chart(K.cx, y + px(4), K.cw, h)
    y = y + h + px(14)
  end
  y = y + px(6)
  c.fill(K.cx, y, K.cw, px(2), "black")
  y = y + px(8)
  local rows = {}
  for i, e in ipairs(entries) do
    rows[i] = {id = "entry", idx = i, text = CATS[e.k][e.c] .. (e.n ~= "" and ("  " .. e.n) or ""), sub = short_date(e.d),
               detail = (e.k == 0 and "-" or "+") .. L.money(e.a), bold = e.k == 1, on = function() Form.open(e) end}
  end
  if #rows == 0 then
    local by0 = y + (K.bottom - y - K.lh.title - K.lh.body - K.btn_h - px(48)) // 2
    c.text(K.cx, by0, "这个月还没有记录", {font = "title", bold = true, w = K.cw, align = "center"})
    c.text(K.cx, by0 + K.lh.title + px(12), "记下每一笔支出和收入，按月看合计和明细", {font = "body", ink = "dark", w = K.cw, align = "center"})
    K.button{id = "add", x = K.cx + K.cw // 4, y = by0 + K.lh.title + K.lh.body + px(48), w = K.cw // 2, primary = true,
             text = "记一笔", font = "title", on = function() Form.open(nil) end}
    return
  end
  K.list(p, rows, y, K.bottom)
end

-- Form ------------------------------------------------------------------------------------------------------------
local f, amount_it
function Form.open(e)
  f = {e = e, k = e and e.k or 0, c = e and e.c or 1, amount = e and L.money(e.a):gsub("%.00$", "") or "",
       d = e and e.d or day, n = e and e.n or ""}
  Form.title = e and "改一笔" or "记一笔"
  K.go(Form)
end

local function paint_amount(it)
  local s = f.amount == "" and "0" or f.amount
  c.text(it.x, it.y, (f.k == 0 and "-" or "+") .. s, {font = "digits_large", w = it.w, align = "right"})
  local note = f.n ~= "" and ("备注：" .. f.n) or ""
  c.text(it.x, it.y + K.lh.digits_large + px(2), note, {font = "small", ink = "dark", w = it.w})
end

local function type_key(k)
  local s = f.amount
  if k == "<" then s = s:sub(1, -2)
  elseif k == "." then if not s:find(".", 1, true) then s = (s == "" and "0" or s) .. "." end
  elseif not s:find("%.%d%d$") and #s < 9 then s = (s == "0" and "" or s) .. k end
  f.amount = s
  K.repaint({amount_it})
end

local function store()
  local a = L.cents(f.amount)
  if not a then return K.toast("先输入数额") end
  local y0, m0 = D.civil_from_days(f.d)
  if f.e then
    for i, x in ipairs(entries) do if x == f.e then table.remove(entries, i) end end
  end
  if y0 ~= ym[1] or m0 ~= ym[2] then
    if f.e then save_month() end
    ym = {y0, m0}
    load_month()
  end
  table.insert(entries, 1, {d = f.d, a = a, k = f.k, c = f.c, n = f.n})
  L.sort(entries)
  save_month()
  K.back()
end

Form.tools = {{text = "备注", on = function()
  K.ask("备注", f.n, 16, function(ok, v) if ok then f.n = v end end)
end}}
Form.draw = function()
  local y = K.top
  K.seg(K.cx, y, K.cw, K.btn_h, {"支出", "收入"}, f.k + 1, function(i)
    if f.k ~= i - 1 then f.k, f.c = i - 1, 1 end
    K.render()
  end, "title", "kind")
  y = y + K.btn_h + px(10)
  amount_it = K.add{x = K.cx, y = y, w = K.cw, h = K.lh.digits_large + K.lh.small + px(6), paint = paint_amount}
  y = y + amount_it.h + px(10)
  local cats, cols, gap = CATS[f.k], 4, px(8)
  local w = (K.cw - gap * (cols - 1)) // cols
  local ch = px(52)
  for i, name in ipairs(cats) do
    local r, col = (i - 1) // cols, (i - 1) % cols
    K.button{id = "cat", idx = i, x = K.cx + col * (w + gap), y = y + r * (ch + gap), w = w, h = ch, text = name,
             sel = f.c == i, on = function() f.c = i; K.render() end}
  end
  y = y + 2 * (ch + gap) + px(2)
  local rel = day - f.d
  K.seg(K.cx, y, K.cw, ch, {"今天", "1 天前", "2 天前"}, rel >= 0 and rel <= 2 and rel + 1 or 0,
        function(i) f.d = day - (i - 1); K.render() end, "body", "day")
  if rel < 0 or rel > 2 then c.text(K.cx, y - K.lh.small - px(2), short_date(f.d), {font = "small", ink = "dark"}) end
  y = y + ch + px(10)
  local by = K.bottom - K.btn_h
  local kh = math.min(px(60), (by - y - px(10) - 3 * gap) // 4)
  local kw = (K.cw - 2 * gap) // 3
  local PAD = {"7", "8", "9", "4", "5", "6", "1", "2", "3", ".", "0", "<"}
  for i, k in ipairs(PAD) do
    local r, col = (i - 1) // 3, (i - 1) % 3
    K.button{id = "key", idx = i, x = K.cx + col * (kw + gap), y = y + r * (kh + gap), w = kw, h = kh,
             text = k == "<" and "退格" or k, font = k == "<" and "body" or "title", on = function() type_key(k) end}
  end
  local specs = {{id = "save", text = "保存", primary = true, on = store}}
  if f.e then
    table.insert(specs, 1, {id = "delete", text = "删除", on = function()
      K.dialog{title = "删除这一笔？", text = CATS[f.e.k][f.e.c] .. " " .. L.money(f.e.a), buttons = {{text = "取消"},
        {text = "删除", primary = true, on = function()
          for i, x in ipairs(entries) do if x == f.e then table.remove(entries, i) end end
          save_month()
          return K.back()
        end}}}
    end})
  end
  K.buttons(K.cx, by, K.cw, K.btn_h, specs)
end

local Clock = {title = "记账本", draw = function()
  c.text(K.cx, K.top + px(60), "设备时钟还没有校准", {font = "title", bold = true, w = K.cw, align = "center"})
  c.text(K.cx, K.top + px(110), "连上网络同步时间后再来记账。", {font = "body", w = K.cw, align = "center"})
end}

return {
  start = function()
    day = K.today()
    if not day then return K.open({Clock}) end
    local y, m = D.civil_from_days(day)
    ym = {y, m}
    load_month()
    K.open({Month})
  end,
  event = K.event,
  stop = function() end,
}
