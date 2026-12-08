-- State store failure semantics: an unreadable store answers nil, "io" (not
-- "unset"), refuses writes with nil, "io", and the app keeps running.
local function report(name, ok, detail)
  print((ok and "PASS " or "FAIL ") .. name .. (detail and (": " .. tostring(detail)) or ""))
end
return {
  start = function()
    local v, why = bobo.state.get("anything")
    if v == nil and why == nil then
      print("INFO healthy store (the script damages it, then restarts)")
      return
    end
    report("damaged store: get -> nil, io", v == nil and why == "io", why)
    local ok, why2 = bobo.state.set("k", "v")
    report("damaged store: set -> nil, io", ok == nil and why2 == "io", why2)
    local keys, why3 = bobo.state.keys()
    report("damaged store: keys -> nil, io", keys == nil and why3 == "io", why3)
    bobo.canvas.clear()
    bobo.canvas.text(20, 60, "store io test")
    bobo.canvas.commit()
  end,
  event = function() end,
}
