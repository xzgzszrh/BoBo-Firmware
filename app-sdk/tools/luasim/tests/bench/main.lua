-- VM speed on the device: runs fixed work in slices (timer.after(0)) and
-- logs instructions per millisecond, then draws the result.
local slices, slice, results = 6, 0, {}
local function work(n)
  local t, s = {}, 0
  for i = 1, n do
    t[i % 64 + 1] = i * 3 // 7 + (i ~ 5)
    s = s + (t[(i * 7) % 64 + 1] or 0)
  end
  local str = {}
  for i = 1, n // 50 do str[#str + 1] = tostring(i) end
  return s + #table.concat(str, ",")
end
local function draw()
  local c, S = bobo.canvas, bobo.screen()
  c.clear()
  local y = S.safe.y + S.status_h + 20
  c.text(20, y, "Lua " .. bobo.lua .. " bench", {font = "title"})
  for i, r in ipairs(results) do
    c.text(20, y + 20 + i * S.line_h.body, r, {font = "body"})
  end
  c.commit()
end
return {
  start = function()
    draw()
    bobo.timer.after(0)
  end,
  event = function(e)
    if e.type ~= "timer" then return end
    slice = slice + 1
    local b0, t0 = bobo.budget().used, bobo.time.ms()
    work(60000)
    local b1, t1 = bobo.budget().used, bobo.time.ms()
    local instr, ms = b1 - b0, math.max(1, t1 - t0)
    local line = string.format("slice %d: %d instr in %d ms = %d instr/ms, heap %d KiB", slice, instr, ms,
                               instr // ms, bobo.budget().heap_used // 1024)
    print("bench " .. line)
    results[#results + 1] = line
    draw()
    if slice < slices then bobo.timer.after(0) end
  end,
}
