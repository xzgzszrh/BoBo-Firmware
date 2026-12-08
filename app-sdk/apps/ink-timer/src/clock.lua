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
