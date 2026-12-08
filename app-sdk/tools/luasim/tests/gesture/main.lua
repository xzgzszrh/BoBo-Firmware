-- System gesture zone over a light app (API7.md §3): a right swipe is the
-- app's unless it starts in the leftmost 5 % of the screen width (the system's
-- Back). The sim script (and the device run) swipe from inside the old 25 %
-- band but outside 5 % (x = 50 on the sim, 80 / 40 on the 4.7" board), from the
-- middle, then from the edge: the app must see every swipe that starts right of
-- 5 % (at least one of them inside the old band) and get stop() for the edge one.
local seen = {}

local function draw()
  local c = bobo.canvas
  c.clear()
  c.text(20, 80, "swipes: " .. #seen, {font = "title"})
  c.commit()
end

return {
  start = function()
    draw()
  end,
  event = function(e)
    if e.type == "swipe" then
      print(string.format("INFO swipe %s from %d,%d", e.dir, e.x, e.y))
      seen[#seen + 1] = e.x
      draw()
    end
  end,
  stop = function()
    local w = bobo.screen().w
    local edge, band = w * 0.05 // 1, w * 0.25 // 1
    local inBand, inEdge = 0, 0
    for _, x in ipairs(seen) do
      if x <= edge then inEdge = inEdge + 1 end
      if x > edge and x <= band then inBand = inBand + 1 end
    end
    local ok = #seen >= 2 and inBand >= 1 and inEdge == 0
    print((ok and "PASS " or "FAIL ") .. "edge swipe stopped the app; app swipes " .. #seen .. ", from the old band "
          .. inBand .. ", from the edge " .. inEdge)
  end,
}
