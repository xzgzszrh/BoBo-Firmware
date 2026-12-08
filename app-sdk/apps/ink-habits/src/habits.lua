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
