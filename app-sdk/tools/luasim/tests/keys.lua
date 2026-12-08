-- test_keys.py prefixes the independent manifest/profile/permission expectations.
local btn = bobo.buttons
local side, keypad = profile == 'gyd7n6', profile == 'e39p1' or profile == 'y1'
local three = {'up', 'down', 'confirm'}
local banned = {'left', 'right', 'back', 'page_back', 'page_forward', 'power', 'home', 'ai', 'UP', 'up\0suffix'}
local function eq(a, b) assert(a == b, tostring(a) .. ' != ' .. tostring(b)) end
local function list(values) return table.concat(values, ',') end
local function invalid(ok, why) eq(ok, nil); eq(why, 'invalid') end
local received = {}
local function events(expected)
  eq(list(received), expected)
  received = {}
end
return {
  start = function()
    -- app.json, not the runtime build level or permissions, selects key discovery.
    eq(bobo.api, 8)
    eq(list(bobo.screen().keys), (api < 8 or side) and 'up,down' or 'up,down,confirm')
    eq(bobo.has('key.up'), true); eq(bobo.has('key.down'), true)
    eq(bobo.has('key.confirm'), api >= 8 and not side)
    eq(bobo.has('buttons.claim'), permitted)
    local available = btn.available()
    eq(list(available.up), side and 'short,double' or 'short,long,double')
    eq(list(available.down), 'short,long,double')
    if side then eq(available.confirm, nil) else eq(list(available.confirm), keypad and 'short,long,double' or 'short') end
    for name in pairs(available) do assert(name == 'up' or name == 'down' or name == 'confirm', name) end
    for _, k in ipairs(banned) do eq(bobo.has('key.' .. k), false) end
    if not permitted then
      local ok, why = btn.claim{keys = three}; eq(ok, nil); eq(why, 'denied'); eq(btn.release(), true)
      return
    end
    local ok, why = btn.bind('up', 'short', 'left')
    if api < 8 then eq(ok, true) else invalid(ok, why) end
    eq(btn.bind('down', 'long', 'confirm'), true)
    eq(select(2, btn.bind('down', 'double', 'confirm')), 'unavailable')
    local c = assert(btn.claim{keys = {'confirm'}, gestures = {'short','long','double'}})
    eq(list(c.keys), side and '' or 'confirm')
    eq(list(c.gestures), side and '' or keypad and 'short,long,double' or 'short')
    local all = assert(btn.claim{keys = three, gestures = {'short','long','double'}})
    eq(list(all.keys), side and 'up,down' or 'up,down,confirm')
    eq(list(all.gestures), 'short,long,double')
    -- Validate atomically: an invalid replacement must not clear the working claim.
    for _, k in ipairs(banned) do invalid(btn.claim{keys = {'up', k}}) end
    invalid(btn.claim{keys = 'left'}); invalid(btn.claim{keys = {left = true}})
    invalid(btn.claim{keys = three, gestures = {'long\0suffix'}})
  end,
  event = function(e)
    if e.type == 'key' then
      if e.claimed then
        eq(e.long, e.gesture == 'long')
        received[#received + 1] = e.key .. ':' .. e.gesture .. (e.source and '/' .. e.source or '')
      else
        eq(e.gesture, nil)
        received[#received + 1] = e.key .. (e.long and ':hold' or '') .. (e.source and '/' .. e.source or '')
      end
    elseif e.type == 'tap' then
      if e.x == 1 then
        if permitted then
          local keys = 'up:short,confirm:long/down' .. (side and '' or ',up:long') .. ',up:double'
          if keypad then keys = keys .. ',up:short,down:double' end
          if not side then keys = keys .. ',confirm:short' end
          if keypad then keys = keys .. ',confirm:long,confirm:double' end
          events(keys .. ',down:short')
        else events('up,down:hold,up:hold,down') end
        eq(btn.release(), true)
      elseif e.x == 2 then
        local plain = not permitted and 'up,down:hold' or (api < 8 and 'left/up' or 'up') .. ',confirm/down'
        if not side then plain = plain .. ',up:hold' end
        if keypad then plain = plain .. (api < 8 and ',left' or ',up') end
        events(plain)
        if permitted then eq(btn.unbind('down', 'long'), true) end
      else
        events('down:hold')
        print('PASS logical key contract')
      end
    end
  end,
}
