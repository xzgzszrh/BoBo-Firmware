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
