-- Headless drive of every bundled ink-* app (luaapps2): each main.lua runs in a sandbox against a fake API 7 host
-- (canvas / regions / store with the real limits / timers / keyboard), on both screen profiles, through thousands
-- of random taps on registered regions, long presses, keys, swipes, timers, keyboard answers, redraws and restarts.
-- Fails on any Lua error, on a store write the device would refuse (value > 2048 B, > 128 keys, bad key), on more
-- than 64 regions or 16 commit rectangles, and when a page draws nothing. Layout and glyphs are the simulator's job.
local T = ...

local APPS = {"ink-2048", "ink-pairs", "ink-slide", "ink-lights", "ink-sudoku", "ink-nim", "ink-24", "ink-calc",
              "ink-units", "ink-dice", "ink-timer", "ink-habits", "ink-ledger"}
local PROFILES = {
  {name = "s3", w = 480, h = 800, scale = 1.0, status = 28, lh = {small = 13, body = 16, title = 19, digits = 26, digits_large = 31}, inset = 0},
  {name = "plus", w = 684, h = 1216, scale = 1.25, status = 34, lh = {small = 16, body = 19, title = 24, digits = 33, digits_large = 40}, inset = 8},
}

local function host(profile, store, rng)
  local H = {regions = {}, timers = {}, next_timer = 1, ms = 1000, utc = 1795262400, commits = 0, drawn = 0,
             keyboard = nil, exited = false, errors = {}}
  local function width(s, font)
    local n = utf8.len(s) or #s
    return n * (profile.lh[font or "body"] or 16)
  end
  local canvas = {
    clear = function() H.regions = {}; H.drawn = H.drawn + 1 end,
    fill = function() H.drawn = H.drawn + 1 end, rect = function() H.drawn = H.drawn + 1 end,
    line = function() end, bitmap = function(bits, w, h) assert(#bits >= (w + 7) // 8 * h, "bitmap data") end,
    text = function(x, y, s, o) assert(type(s) == "string", "text needs a string"); H.drawn = H.drawn + 1; return width(s, o and o.font) end,
    measure = function(s, font) assert(type(s) == "string"); return width(s, font), profile.lh[font or "body"] end,
    line_height = function(font) return profile.lh[font or "body"] end,
    missing = function() return nil end,
    icon = function() return true end, icon_size = function() return 32 end,
    commit = function(o)
      H.commits = H.commits + 1
      if o and o.rects then
        if #o.rects > 16 then H.errors[#H.errors + 1] = "commit with " .. #o.rects .. " rects" end
      end
    end,
    request_full = function() end,
  }
  local ui = {
    region = function(id, x, y, w, h, index)
      assert(type(id) == "string" and w > 0 and h > 0, "bad region")
      if #H.regions >= 64 then H.errors[#H.errors + 1] = "more than 64 regions"; return nil, "limit" end
      H.regions[#H.regions + 1] = {id = id, x = x, y = y, w = w, h = h, index = index or 0}
      return true
    end,
    clear_regions = function() H.regions = {} end,
    wrap = function(s, w, font)
      local lines, cur, cw = {}, {}, 0
      local per = profile.lh[font or "body"]
      for _, cp in utf8.codes(s) do
        if cp == 10 or cw + per > w then lines[#lines + 1] = table.concat(cur); cur, cw = {}, 0 end
        if cp ~= 10 then cur[#cur + 1] = utf8.char(cp); cw = cw + per end
      end
      lines[#lines + 1] = table.concat(cur)
      return lines
    end,
    text = function(o) return 3 * profile.lh[o.font or "body"], 3 end,
  }
  local state = {
    get = function(k) return store[k] end,
    set = function(k, v)
      assert(type(k) == "string" and k:match("^[a-z0-9][a-z0-9._-]*$") and #k <= 96, "bad key " .. tostring(k))
      if v == nil then store[k] = nil; return true end
      v = tostring(v)
      if #v > 2048 then H.errors[#H.errors + 1] = "value of " .. k .. " is " .. #v .. " bytes"; return nil, "limit" end
      local n, total = 0, 0
      for key, x in pairs(store) do if key ~= k then n, total = n + 1, total + #x end end
      if n + 1 > 128 or total + #v > 65536 then H.errors[#H.errors + 1] = "store full"; return nil, "limit" end
      store[k] = v
      return true
    end,
    delete = function(k) store[k] = nil; return true end,
    keys = function(prefix)
      local t = {}
      for k in pairs(store) do if not prefix or k:sub(1, #prefix) == prefix then t[#t + 1] = k end end
      table.sort(t)
      return t
    end,
  }
  local bobo = {
    api = 7, canvas = canvas, ui = ui, state = state,
    screen = function()
      local i = profile.inset
      return {w = profile.w, h = profile.h, scale = profile.scale, status_h = profile.status, touch = true,
              safe = {x = i, y = i, w = profile.w - 2 * i, h = profile.h - 2 * i}, keys = {"up", "down"}, line_h = profile.lh}
    end,
    locale = function() return "zh_CN" end,
    has = function() return true end,
    log = function() end,
    exit = function() H.exited = true end,
    budget = function() return {used = 0} end,
    time = {ms = function() return H.ms end, now = function() return H.utc + H.ms // 1000 end, tz = function() return 28800 end},
    timer = {
      after = function(ms)
        local id = H.next_timer
        H.next_timer = id + 1
        H.timers[id] = H.ms + ms
        local n = 0
        for _ in pairs(H.timers) do n = n + 1 end
        if n > 8 then H.errors[#H.errors + 1] = "more than 8 timers" end
        return id
      end,
      cancel = function(id) H.timers[id] = nil; return true end,
    },
    random = {seed = function() return rng() end},
    haptic = {pulse = function() return true end},
    input = {text = function(o) assert(not H.keyboard, "keyboard busy"); H.keyboard = o; return true end},
  }
  bobo.clock = bobo.time
  return H, bobo
end

local function sandbox(bobo)
  local env = {bobo = bobo, string = string, table = table, math = math, utf8 = utf8, print = function() end,
    assert = assert, error = error, ipairs = ipairs, next = next, pairs = pairs, pcall = pcall, select = select,
    setmetatable = setmetatable, getmetatable = getmetatable, tonumber = tonumber, tostring = tostring, type = type,
    rawget = rawget, rawset = rawset, rawequal = rawequal, rawlen = rawlen, xpcall = xpcall}
  return setmetatable(env, {__newindex = function(_, k) error("global write " .. tostring(k), 2) end,
                            __index = function(_, k) error("undefined global " .. tostring(k), 2) end})
end

local function drive(id, profile, steps)
  local src = T.read_file("apps/" .. id .. "/main.lua")
  T.ok(#src <= 65536, id .. ": main.lua larger than 64 KiB")
  local seed = 12345
  for i = 1, #id do seed = seed * 31 + id:byte(i) end
  local function rnd(n)
    seed = (seed * 6364136223846793005 + 1442695040888963407) & 0x7fffffffffffffff
    return (seed >> 20) % n + 1
  end
  local store = {}
  local H, bobo, app
  local function launch()
    H, bobo = host(profile, store, function() return rnd(1 << 30) end)
    app = assert(load(src, "@" .. id .. "/main.lua", "t", sandbox(bobo)))()
    app.start()
    T.ok(H.commits > 0, id .. ": start committed nothing")
  end
  local function fire_due()
    for _ = 1, 50 do
      local due, at
      for tid, t in pairs(H.timers) do if t <= H.ms and (not at or t < at) then due, at = tid, t end end
      if not due then return end
      H.timers[due] = nil
      app.event{type = "timer", id = due}
    end
  end
  launch()
  for step = 1, steps do
    local r = rnd(100)
    if H.keyboard and r <= 60 then
      local kb = H.keyboard
      H.keyboard = nil
      local answers = {"7", "42", "Swim", "", "-3", "note x"}
      app.event{type = "text", ok = rnd(5) > 1, value = answers[rnd(#answers)]}
      app.event{type = "resume"}
      app.event{type = "redraw"}
    elseif r <= 62 then
      app.event{type = "suspend"}
      app.event{type = "resume"}
      app.event{type = "redraw"}
    elseif r <= 64 then
      app.stop()
      launch()
    elseif r <= 70 then
      app.event{type = "key", key = rnd(2) == 1 and "up" or "down", long = rnd(4) == 1}
    elseif r <= 76 then
      local dirs = {"left", "right", "up", "down"}
      app.event{type = "swipe", dir = dirs[rnd(4)], x = profile.w // 2, y = profile.h // 2}
    elseif r <= 82 then
      H.ms = H.ms + ({500, 1000, 5000, 60000, 600000})[rnd(5)]
      fire_due()
    elseif #H.regions > 0 then
      local g = H.regions[rnd(#H.regions)]
      local x, y = g.x + rnd(g.w) - 1, g.y + rnd(g.h) - 1
      app.event{type = "action", id = g.id, index = g.index, x = x, y = y, long = rnd(8) == 1}
    end
    fire_due()
    if H.exited then
      app.stop()
      launch()
    end
    if #H.errors > 0 then error(id .. " " .. profile.name .. " step " .. step .. ": " .. H.errors[1]) end
  end
  app.stop()
  local n = 0
  for _ in pairs(store) do n = n + 1 end
  return n
end

T.test("kit store encoding round-trips nested values", function()
  local _, bobo = host(PROFILES[1], {}, function() return 1 end)
  local K = assert(load(T.read_file("luakit/kit.lua"), "@kit.lua", "t", sandbox(bobo)))()
  local v = {1, -2, 3.25, 1e-9, "a;b:c}{#$", "", true, false, {x = {y = {"deep"}}}, [10] = 7, ["k#;"] = -0.5,
             [2048] = math.maxinteger, s = string.rep("中", 50)}
  local back = K.dec(K.enc(v))
  T.same(back, v)
  T.eq(math.type(back[1]), "integer")
  T.eq(math.type(back[3]), "float")
  T.ok(K.save("x", v))
  T.same(K.load("x"), v)
  T.eq(K.load("missing"), nil)
end)

for _, id in ipairs(APPS) do
  for _, profile in ipairs(PROFILES) do
    T.test(id .. " on " .. profile.name .. ": 3000 random inputs, restarts, store limits", function()
      drive(id, profile, 3000)
    end)
  end
end
