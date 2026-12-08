-- Crash isolation: every failure ends the session with a clean error (the
-- device shows the error page and returns to the launcher; nothing reboots).
--   key up    endless loop inside pcall      -> budget (pcall cannot swallow it)
--   key down  unbounded allocation           -> memory (1 MiB heap cap)
--   tap       runtime error                  -> runtime, with file:line
--   swipe     bobo.exit()                    -> clean exit, stop() runs
return {
  start = function()
    local c = bobo.canvas
    c.clear()
    c.text(20, 60, "limits test", {font = "title"})
    c.commit()
  end,
  event = function(e)
    if e.type == "key" and e.key == "up" then
      local n = 0
      while true do
        pcall(function() while true do n = n + 1 end end)
      end
    elseif e.type == "key" and e.key == "down" then
      local t = {}
      for i = 1, 1e9 do t[i] = string.rep("x", 1000) .. i end
    elseif e.type == "tap" then
      local cfg = nil
      return cfg.missing_field
    elseif e.type == "swipe" then
      bobo.exit()
      while true do end  -- cut short by the exit
    end
  end,
  stop = function() print("stop ran") end,
}
