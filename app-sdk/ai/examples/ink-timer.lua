-- ==== 模块 clock ====
local clock = (function()
-- clock.lua: countdown and stopwatch state for ink-timer. Times are whole seconds from the host (`now`);
-- a running timer is kept as its end / start time, so it survives the app being closed.
local M = {}

function M.countdown(sec) return {total = sec, left = sec, ends = nil} end
function M.cd_left(t, now) return t.ends and math.max(0, t.ends - now) or t.left end
function M.cd_start(t, now) if not t.ends and t.left > 0 then t.ends = now + t.left end end
function M.cd_pause(t, now) if t.ends then t.left, t.ends = math.max(0, t.ends - now), nil end end
function M.cd_reset(t) t.left, t.ends = t.total, nil end

function M.stopwatch() return {acc = 0, since = nil, laps = {}} end
function M.sw_elapsed(s, now) return s.acc + (s.since and now - s.since or 0) end
function M.sw_start(s, now) if not s.since then s.since = now end end
function M.sw_pause(s, now) if s.since then s.acc, s.since = s.acc + now - s.since, nil end end
function M.sw_reset(s) s.acc, s.since, s.laps = 0, nil, {} end
-- A lap keeps the total and the split since the previous lap (newest first, 20 kept).
function M.sw_lap(s, now)
  local total = M.sw_elapsed(s, now)
  local prev = s.laps[1] and s.laps[1][1] or 0
  table.insert(s.laps, 1, {total, total - prev})
  if #s.laps > 20 then s.laps[21] = nil end
end

-- "25:00" style for any number of seconds (hours roll into minutes up to 999).
function M.mmss(sec) return string.format("%02d:%02d", sec // 60, sec % 60) end
function M.hms(sec)
  if sec >= 3600 then return string.format("%d:%02d:%02d", sec // 3600, sec // 60 % 60, sec % 60) end
  return M.mmss(sec)
end

-- What a countdown shows: whole minutes (rounded up) while more than a minute is left, then seconds.
-- Returns the text and the seconds until the text next changes (for an e-ink friendly refresh).
function M.cd_face(left)
  if left > 60 then
    local next_change = (left - 1) % 60 + 1
    if left - next_change <= 60 then next_change = left - 60 end
    return tostring((left + 59) // 60), "分钟", next_change
  end
  return M.mmss(left), "", 1
end

return M
end)()

-- ==== 模块 focus ====
local focus = (function()
-- focus-timer/engine.lua -- 专注番茄 timer state machine (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. Nothing reads a
-- clock: every call takes `now` (UTC seconds from the host) and, where a day
-- matters, the time zone offset. A running phase is stored by its end time,
-- so it survives the app being closed while the device sleeps; whatever ends
-- while nobody looks is settled by tick() on the next start (late = true).
--
-- The app id cannot be "pomodoro" (a reserved built-in, see spec.md 4.1);
-- this engine follows the built-in's rules (focus / short / long breaks,
-- long break every N rounds, optional auto start) so both behave alike.

local M = {}

M.DEFAULTS = {focus = 25, short = 5, long = 15, every = 4, auto = false}
M.LIMITS = {focus = {1, 120}, short = {1, 30}, long = {5, 60}, every = {2, 8}}
M.LATE = 60 -- seconds: a phase that ended longer ago than this is "late"
M.KEEP_DAYS = 35

function M.settings(s)
  s = s or {}
  local out = {}
  for k, v in pairs(M.DEFAULTS) do out[k] = v end
  for k, lim in pairs(M.LIMITS) do
    local v = math.tointeger(s[k])
    if v then out[k] = math.max(lim[1], math.min(lim[2], v)) end
  end
  if s.auto ~= nil then out.auto = s.auto == true end
  return out
end

function M.new(settings)
  return {phase = "idle", timed = "focus", ends = nil, left = nil, rounds = 0,
    settings = M.settings(settings), days = {}}
end

function M.length(st, phase)
  return st.settings[phase] * 60
end

local function running(st) return st.phase == "focus" or st.phase == "short" or st.phase == "long" end
M.running = running

function M.start(st, now)
  if st.phase ~= "idle" then return false end
  st.phase = st.timed
  st.ends = now + M.length(st, st.timed)
  st.left = nil
  return true
end

function M.pause(st, now)
  if not running(st) then return false end
  st.left = math.max(0, st.ends - now)
  st.timed = st.phase
  st.phase = "paused"
  st.ends = nil
  return true
end

function M.resume(st, now)
  if st.phase ~= "paused" then return false end
  st.phase = st.timed
  st.ends = now + st.left
  st.left = nil
  return true
end

function M.stop(st)
  st.phase, st.timed, st.ends, st.left, st.rounds = "idle", "focus", nil, nil, 0
end

local function following(st, finished)
  if finished == "focus" then
    return (st.rounds % st.settings.every == 0) and "long" or "short"
  end
  return "focus"
end

-- Ends the current (or due) phase without counting it: a skipped focus is
-- followed by a short break, a skipped break by focus (a long one also
-- closes the cycle).
function M.skip(st, now)
  local cur = running(st) and st.phase or st.timed
  if st.phase == "idle" and cur == "focus" then return false end
  local nxt = "focus"
  if cur == "focus" then
    nxt = "short"
  elseif cur == "long" then
    st.rounds = 0
  end
  st.phase, st.timed, st.ends, st.left = "idle", nxt, nil, nil
  if st.settings.auto then M.start(st, now) end
  return true
end

function M.remaining(st, now)
  if running(st) then return math.max(0, st.ends - now) end
  if st.phase == "paused" then return st.left end
  return M.length(st, st.timed)
end

-- Minutes shown (rounded up: 24:01 left reads 25).
function M.minutes(st, now) return (M.remaining(st, now) + 59) // 60 end

-- Settles a phase whose time is up. Returns nil, or
-- {ended = "focus"|"short"|"long", next = phase, late = bool, day = n}.
function M.tick(st, now, tz)
  if not running(st) or now < st.ends then return nil end
  local ended, ends = st.phase, st.ends
  local late = now - ends > M.LATE
  local day = (ends + (tz or 0)) // 86400 -- the day the phase really ended
  if ended == "focus" then
    st.rounds = st.rounds + 1
    st.days[day] = (st.days[day] or 0) + 1
  end
  local nxt = following(st, ended)
  if ended == "long" then st.rounds = 0 end -- a long break closes the cycle
  st.timed, st.ends, st.left = nxt, nil, nil
  if st.settings.auto and not late then
    st.phase = nxt
    st.ends = ends + M.length(st, nxt)
  else
    st.phase = "idle"
  end
  M.prune(st, day)
  return {ended = ended, next = nxt, late = late, day = day}
end

-- When the host should wake the user (alarm / vibration), or nil.
function M.next_alarm(st)
  if running(st) then return st.ends end
  return nil
end

function M.prune(st, today)
  for d in pairs(st.days) do
    if d <= today - M.KEEP_DAYS then st.days[d] = nil end
  end
end

-- Counts of the last 7 days, oldest first (for a 7-bar chart).
function M.week(st, today)
  local t = {}
  for k = 6, 0, -1 do t[#t + 1] = st.days[today - k] or 0 end
  return t
end

function M.today_count(st, today) return st.days[today] or 0 end

-- Save: "ftv1;phase;timed;ends;left;rounds;focus,short,long,every,auto;day:n,..."
function M.encode(st)
  local s = st.settings
  local days = {}
  for d, n in pairs(st.days) do days[#days + 1] = d .. ":" .. n end
  table.sort(days)
  return string.format("ftv1;%s;%s;%d;%d;%d;%d,%d,%d,%d,%d;%s", st.phase, st.timed, st.ends or 0,
    st.left or 0, st.rounds, s.focus, s.short, s.long, s.every, s.auto and 1 or 0, table.concat(days, ","))
end

local PHASES = {idle = true, paused = true, focus = true, short = true, long = true}

function M.decode(text)
  if type(text) ~= "string" then return nil, "bad save" end
  local phase, timed, ends, left, rounds, f, sh, lo, ev, au, days =
    text:match("^ftv1;(%a+);(%a+);(%d+);(%d+);(%d+);(%d+),(%d+),(%d+),(%d+),([01]);([%d:,%-]*)$")
  if not phase or not PHASES[phase] or not PHASES[timed] or timed == "idle" or timed == "paused" then
    return nil, "bad save"
  end
  local st = M.new({focus = tonumber(f), short = tonumber(sh), long = tonumber(lo), every = tonumber(ev),
    auto = au == "1"})
  st.phase, st.timed, st.rounds = phase, timed, tonumber(rounds)
  if running(st) then st.ends = tonumber(ends) end
  if phase == "paused" then st.left = tonumber(left) end
  for d, n in days:gmatch("(%-?%d+):(%d+)") do st.days[tonumber(d)] = tonumber(n) end
  return st
end

return M
end)()

-- ==== 界面（K = kit）====
-- ink-timer: 计时器 — countdown, stopwatch with laps, focus (pomodoro, engine apps/focus-timer/engine.lua).
-- Foreground only (alarm.at is a stub in API 7): running timers are stored by their end / start time, so closing
-- the app does not lose them, and the next start settles what ended meanwhile. E-ink: a countdown face changes once
-- a minute and only the last minute ticks every second; the stopwatch face ticks every second while it runs.
local K, C, F = kit, clock, focus
local c, px = K.c, K.px

local PRESETS = {1, 3, 5, 10, 15, 25, 30, 45, 60}
local TABS = {"倒计时", "秒表", "专注"}
local PHASE = {focus = "专注", short = "短休息", long = "长休息"}
local st = {tab = 1, cd = C.countdown(25 * 60), sw = C.stopwatch(), ft = nil, log = {}}
local Main, Settings, Records = {}, {}, {}
local face, tick_id

local function now() return bobo.time.now() or bobo.time.ms() // 1000 end
local function today() return (now() + bobo.time.tz()) // 86400 end
local function save()
  local ft = st.ft
  st.ft = nil
  st.fts = F.encode(ft)
  K.save("st", st)
  st.ft = ft
end

local function log(text)
  local t = now() + bobo.time.tz()
  table.insert(st.log, 1, {text, string.format("%d:%02d", t // 3600 % 24, t // 60 % 60)})
  if #st.log > 30 then st.log[31] = nil end
end

local function buzz(n)
  if bobo.has("haptic") then
    bobo.haptic.pulse(500)
    if n > 1 then K.after(800, function() buzz(n - 1) end) end
  end
end

local schedule
local function alert(title, text)
  buzz(3)
  save()
  K.dialog{title = title, text = text, buttons = {{text = "好", primary = true}}}
end

-- Settles whatever is due; true when something ended.
local function settle()
  local t = now()
  if st.cd.ends and C.cd_left(st.cd, t) == 0 then
    st.cd.left, st.cd.ends = 0, nil
    log("倒计时 " .. C.hms(st.cd.total) .. " 完成")
    C.cd_reset(st.cd)
    alert("时间到", "倒计时 " .. C.hms(st.cd.total) .. " 结束了。")
    return true
  end
  local r = F.tick(st.ft, t, bobo.time.tz())
  if r then
    if r.ended == "focus" then log("专注 " .. st.ft.settings.focus .. " 分钟完成") end
    alert(r.ended == "focus" and "专注结束" or "休息结束",
          (r.ended == "focus" and "休息一下吧。" or "准备开始下一轮专注。") .. (r.late and "（在应用关闭时结束）" or ""))
    return true
  end
end

schedule = function()
  K.cancel(tick_id)
  local t, wait = now(), nil
  local function sooner(s) if s and (not wait or s < wait) then wait = s end end
  if st.cd.ends then
    local left = C.cd_left(st.cd, t)
    local _, _, w = C.cd_face(left)
    sooner(st.tab == 1 and w or left)
  end
  if st.sw.since and st.tab == 2 then sooner(1) end
  if F.running(st.ft) then
    local left = F.remaining(st.ft, t)
    local _, _, w = C.cd_face(left)
    sooner(st.tab == 3 and w or left)
  end
  if wait then
    tick_id = K.after(math.max(1, wait) * 1000, function()
      tick_id = nil
      if not settle() and K.page() == Main and not K.modal() then K.repaint({face}) end
      schedule()
    end)
  end
end

local function changed()
  save()
  K.render()
  schedule()
end

-- Faces ---------------------------------------------------------------------------------------------------------
local function big(it, text, unit, sub)
  local y = it.y + px(10)
  if sub then
    c.text(it.x, y, sub, {font = "title", bold = true, w = it.w, align = "center"})
    y = y + K.lh.title + px(10)
  end
  local font = c.missing(text, "digits_large") and "title" or "digits_large"
  local tw = c.measure(text, font)
  local uw = unit ~= "" and c.measure(unit, "title") + px(8) or 0
  local x = it.x + (it.w - tw - uw) // 2
  c.text(x, y, text, {font = font})
  if uw > 0 then c.text(x + tw + px(8), y + K.lh[font] - K.lh.title, unit, {font = "title"}) end
  return y + K.lh[font] + px(12)
end
local function bar(it, y, done, total)
  local w = it.w - px(40)
  c.rect(it.x + px(20), y, w, px(14), {width = px(2), radius = px(7)})
  local f = total > 0 and w * done // total or 0
  if f > 0 then c.fill(it.x + px(20), y, f, px(14), "black", px(7)) end
end

-- Dial: 60 ticks around a circle of diameter d centred at (cx, cy); the first `on` ticks are thick (progress), every
-- fifth tick is longer. Sub-title, the time and a note sit in the middle. Its size follows the free height.
local function dial(cx, cy, d, on, sub, text, unit, note)
  local r = d // 2
  for i = 0, 59 do
    local a = i * math.pi / 30 - math.pi / 2
    local long = i % 5 == 0
    local r1 = r - (i < on and px(18) or (long and px(16) or px(8)))
    local ca, sa = math.cos(a), math.sin(a)
    c.line(cx + math.floor(ca * r1 + 0.5), cy + math.floor(sa * r1 + 0.5), cx + math.floor(ca * r + 0.5),
           cy + math.floor(sa * r + 0.5), {width = i < on and px(5) or (long and px(3) or math.max(1, px(1.5)))})
  end
  local inner = math.floor(d * 0.72)
  local font = c.missing(text, "digits_large") and "title" or "digits_large"
  local uw = unit ~= "" and c.measure(unit, "title") + px(6) or 0
  if c.measure(text, font) + uw > inner then font = "digits" end
  local tw = c.measure(text, font)
  local ty = cy - K.lh[font] // 2
  c.text(cx - inner // 2, ty - K.lh.title - px(8), sub, {font = "title", bold = true, w = inner, align = "center"})
  local x = cx - (tw + uw) // 2
  c.text(x, ty, text, {font = font})
  if uw > 0 then c.text(x + tw + px(6), ty + K.lh[font] - K.lh.title, unit, {font = "title"}) end
  if note then c.text(cx - inner // 2, ty + K.lh[font] + px(8), note, {font = "body", ink = "dark", w = inner, align = "center"}) end
end
local function dial_fits(it, d) return d >= px(190) end

local function paint_cd(it)
  local left = C.cd_left(st.cd, now())
  local text, unit = C.cd_face(left)
  if not st.cd.ends and left == st.cd.total then text, unit = C.hms(left), "" end
  local sub = st.cd.ends and "还剩" or (left < st.cd.total and "已暂停" or "倒计时")
  local d = math.min(it.w, it.h)
  if dial_fits(it, d) then
    local on = st.cd.total > 0 and (st.cd.total - left) * 60 // st.cd.total or 0
    return dial(it.x + it.w // 2, it.y + it.h // 2, d, on, sub, text, unit, left < st.cd.total and ("共 " .. C.hms(st.cd.total)) or nil)
  end
  local y = big(it, text, unit, sub)
  bar(it, y, st.cd.total - left, st.cd.total)
end
local function sw_dial(it)
  -- The dial above the laps: the laps keep up to four rows under it.
  local lap_h = K.lh.body + px(8)
  local rows = math.min(#st.sw.laps, 4)
  return math.min(it.w, it.h - rows * lap_h - (rows > 0 and px(12) or 0)), lap_h
end
local function paint_sw(it)
  local e = C.sw_elapsed(st.sw, now())
  local sub = st.sw.since and "计时中" or (e > 0 and "已暂停" or "秒表")
  local d, lap_h = sw_dial(it)
  local y
  if dial_fits(it, d) then
    local rows = math.min(#st.sw.laps, 4)
    local top = it.y + (it.h - d - rows * lap_h - (rows > 0 and px(12) or 0)) // 2
    dial(it.x + it.w // 2, top + d // 2, d, e % 60, sub, C.hms(e), "", #st.sw.laps > 0 and ("已计 " .. #st.sw.laps .. " 次") or nil)
    y = top + d + px(12)
  else
    y = big(it, C.hms(e), "", sub)
  end
  for k, lap in ipairs(st.sw.laps) do
    if y + K.lh.body > it.y + it.h then break end
    c.text(it.x + px(20), y, "第 " .. (#st.sw.laps - k + 1) .. " 次", {font = "body"})
    c.text(it.x, y, "+" .. C.hms(lap[2]) .. "   " .. C.hms(lap[1]), {font = "body", w = it.w - px(20), align = "right"})
    y = y + K.lh.body + px(8)
  end
end
local function paint_ft(it)
  local ft, t = st.ft, now()
  local left = F.remaining(ft, t)
  local text, unit = C.cd_face(left)
  local running = F.running(ft)
  local sub = running and PHASE[ft.phase] or (ft.phase == "paused" and (PHASE[ft.timed] .. " · 已暂停") or ("下一段：" .. PHASE[ft.timed]))
  local total = F.length(ft, running and ft.phase or ft.timed)
  local note = "本轮第 " .. (ft.rounds % ft.settings.every + 1) .. " 段专注 · 今天完成 " .. F.today_count(ft, today()) .. " 次"
  local d = math.min(it.w, it.h - K.lh.body - px(16))
  if dial_fits(it, d) then
    local top = it.y + (it.h - d - K.lh.body - px(16)) // 2
    dial(it.x + it.w // 2, top + d // 2, d, total > 0 and (total - left) * 60 // total or 0, sub, text, unit)
    c.text(it.x, top + d + px(16), note, {font = "body", ink = "dark", w = it.w, align = "center"})
    return
  end
  local y = big(it, text, unit, sub)
  bar(it, y, total - left, total)
  y = y + px(34)
  c.text(it.x, y, note, {font = "body", ink = "dark", w = it.w, align = "center"})
end

Main.title = "计时器"
Main.tools = {{text = "记录", on = function() K.go(Records) end}}
Main.draw = function()
  local y = K.top
  K.seg(K.cx, y, K.cw, K.btn_h, TABS, st.tab, function(i) st.tab = i; changed() end, nil, "tab")
  y = y + K.btn_h + px(16)
  local by = K.bottom - K.btn_h
  local t = st.tab
  if t == 1 then
    local cd = st.cd
    local idle = not cd.ends and cd.left == cd.total
    -- The face takes what the presets and the stepper leave (all of it while the countdown runs).
    local fh = by - px(16) - y - (idle and (3 * (K.btn_h + K.gap) + px(18) + K.btn_h + K.gap) or 0)
    face = K.add{x = K.cx, y = y, w = K.cw, h = fh, paint = paint_cd}
    y = y + fh + px(12)
    if idle then
      local cols, gap = 3, K.gap
      local w = (K.cw - gap * 2) // cols
      for i, m in ipairs(PRESETS) do
        local r, col = (i - 1) // cols, (i - 1) % cols
        K.button{id = "preset", idx = i, x = K.cx + col * (w + gap), y = y + r * (K.btn_h + gap), w = w,
                 text = m .. " 分钟", sel = cd.total == m * 60, on = function() st.cd = C.countdown(m * 60); changed() end}
      end
      y = y + 3 * (K.btn_h + gap) + px(6)
      K.stepper(y, "微调", (cd.total // 60) .. " 分",
        function() if cd.total > 60 then st.cd = C.countdown(cd.total - 60); changed() end end,
        function() if cd.total < 180 * 60 then st.cd = C.countdown(cd.total + 60); changed() end end)
    end
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {id = "start", text = cd.ends and "暂停" or (idle and "开始" or "继续"), primary = true, on = function()
        if cd.ends then C.cd_pause(cd, now()) else C.cd_start(cd, now()) end
        changed()
      end},
      {id = "reset", text = "重置", dim = idle, on = function() C.cd_reset(cd); changed() end},
    })
  elseif t == 2 then
    local sw = st.sw
    face = K.add{x = K.cx, y = y, w = K.cw, h = by - y - px(16), paint = paint_sw}
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {id = "start", text = sw.since and "暂停" or "开始", primary = true, on = function()
        if sw.since then C.sw_pause(sw, now()) else C.sw_start(sw, now()) end
        changed()
      end},
      {id = "lap", text = "计次", dim = not sw.since, on = function()
        if sw.since then C.sw_lap(sw, now()); save(); K.repaint({face}) end
      end},
      {id = "reset", text = "重置", on = function()
        if C.sw_elapsed(sw, now()) > 0 then log("秒表 " .. C.hms(C.sw_elapsed(sw, now()))) end
        C.sw_reset(sw)
        changed()
      end},
    })
  else
    local ft = st.ft
    local fh = by - px(16) - y - K.row_h - px(12)
    face = K.add{x = K.cx, y = y, w = K.cw, h = fh, paint = paint_ft}
    y = y + fh + px(12)
    K.row{id = "settings", y = y, text = "设置", detail = ft.settings.focus .. " / " .. ft.settings.short .. " / " ..
          ft.settings.long .. " 分", chevron = true, on = function() K.go(Settings) end}
    local running = F.running(ft)
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {id = "start", text = running and "暂停" or (ft.phase == "paused" and "继续" or "开始"), primary = true, on = function()
        local t2 = now()
        if running then F.pause(ft, t2) elseif ft.phase == "paused" then F.resume(ft, t2) else F.start(ft, t2) end
        changed()
      end},
      {id = "skip", text = "跳过", on = function() F.skip(ft, now()); changed() end},
      {id = "stop", text = "停止", on = function() F.stop(ft); changed() end},
    })
  end
end

Settings.title = "专注设置"
Settings.draw = function()
  local s = st.ft.settings
  local y = K.top
  local function step(label, key, unit)
    local lim = F.LIMITS[key]
    y = K.stepper(y, label, s[key] .. unit,
      function() if s[key] > lim[1] then s[key] = s[key] - 1; save(); K.render() end end,
      function() if s[key] < lim[2] then s[key] = s[key] + 1; save(); K.render() end end)
  end
  step("专注", "focus", " 分")
  step("短休息", "short", " 分")
  step("长休息", "long", " 分")
  step("长休息间隔", "every", " 轮")
  y = y + px(10)
  c.text(K.cx, y, "一段结束后", {font = "body", ink = "dark"})
  y = y + K.lh.body + px(8)
  K.seg(K.cx, y, K.cw, K.btn_h, {"等我点开始", "自动开始下一段"}, s.auto and 2 or 1,
        function(i) s.auto = i == 2; save(); K.render() end, "body", "auto")
  c.text(K.cx, y + K.btn_h + px(24), "改动从下一段开始生效。", {font = "small", ink = "dark", w = K.cw})
end

Records.title = "记录"
Records.draw = function(p)
  local week = F.week(st.ft, today())
  local y = K.top
  c.text(K.cx, y, "近 7 天专注次数", {font = "body", bold = true})
  y = y + K.lh.body + px(10)
  local h, gap = px(110), px(10)
  local w = (K.cw - gap * 6) // 7
  local top = 1
  for _, n in ipairs(week) do top = math.max(top, n) end
  for i, n in ipairs(week) do
    local x = K.cx + (i - 1) * (w + gap)
    local bh = n * (h - K.lh.small) // top
    c.fill(x, y + h - bh, w, math.max(bh, 2), i == 7 and "black" or "dark")
    c.text(x, y + h + px(4), tostring(n), {font = "small", w = w, align = "center"})
  end
  y = y + h + K.lh.small + px(20)
  local rows = {}
  for i, l in ipairs(st.log) do rows[i] = {id = "log", idx = i, text = l[1], detail = l[2], on = function() end} end
  K.list(p, rows, y, K.bottom, "完成的计时会记在这里")
end

return {
  start = function()
    st = K.load("st") or st
    st.ft = st.fts and F.decode(st.fts) or F.new()
    K.open(st.page == "records" and {Main, Records} or {Main})
    settle()
    schedule()
  end,
  event = function(e)
    K.event(e)
    if e.type == "resume" or e.type == "redraw" then settle(); schedule() end
  end,
  stop = function()
    st.page = K.page() == Records and "records" or nil
    save()
  end,
}
