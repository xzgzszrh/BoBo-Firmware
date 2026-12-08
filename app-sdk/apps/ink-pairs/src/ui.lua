-- ink-pairs: 记忆配对 (engine: apps/memory-match/engine.lua). Pages: home (continue / new / deck size / records /
-- help) -> game -> result dialog. A mismatched pair stays face up until the next tap (no timers on e-ink).
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

-- 18 symbols, 8 x 8 bits each (1 = ink), drawn scaled.
local SYM = {
  "\x66\xFF\xFF\xFF\x7E\x3C\x18\x00", "\x18\x3C\x7E\xFF\x7E\x3C\x18\x00", "\xFF\x81\x81\x81\x81\x81\x81\xFF",
  "\x3C\x7E\xFF\xFF\xFF\xFF\x7E\x3C", "\x3C\x42\x81\x81\x81\x81\x42\x3C", "\x18\x18\x3C\x3C\x7E\x7E\xFF\xFF",
  "\x18\x18\x18\xFF\xFF\x18\x18\x18", "\xC3\xE7\x7E\x3C\x3C\x7E\xE7\xC3", "\x18\x18\xFF\x7E\x3C\x7E\x66\x81",
  "\x3C\x70\xE0\xE0\xE0\xE0\x70\x3C", "\x18\x3C\x7E\xFF\x18\x18\x18\x18", "\x00\x7E\x7E\x7E\x7E\x7E\x7E\x00",
  "\xAA\x55\xAA\x55\xAA\x55\xAA\x55", "\xFF\x00\xFF\x00\xFF\x00\xFF\x00", "\xFF\x7E\x3C\x18\x18\x3C\x7E\xFF",
  "\x18\x3C\x7E\xFF\x81\x81\x99\xFF", "\xFF\xFF\x18\x18\x18\x18\x18\x18", "\x3C\x42\xA5\x81\xA5\x99\x42\x3C",
}
local SIZES = {{"small", "4×4", 8}, {"medium", "5×4", 10}, {"large", "6×6", 18}}
local st = {size = 1, rec = {}}  -- rec[size] = {moves=, wins=, stars=}
local g, rng, last
local Game, Home = {}, {}
local cards, status = {}, nil

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then
    bobo.state.set("g", E.encode(g))
    bobo.state.set("ms", g.ms)
  else
    bobo.state.delete("g")
  end
end

local function new_game()
  local s = E.SIZES[SIZES[st.size][1]]
  g = E.new_game(s.rows, s.cols, rng)
  g.ms, last = 0, bobo.time.ms()
  bobo.log("deck " .. table.concat(g.deck, ","))
  save()
end

local function geo()
  local top = K.top + K.lh.title + px(20)
  local bottom = K.bottom - K.btn_h - px(20)
  local gap = px(8)
  local cw = (K.cw - gap * (g.cols - 1)) // g.cols
  local ch = math.min((bottom - top - gap * (g.rows - 1)) // g.rows, cw * 4 // 3)
  local h = ch * g.rows + gap * (g.rows - 1)
  return K.x0 + (K.w - (cw * g.cols + gap * (g.cols - 1))) // 2, top + (bottom - top - h) // 2, cw, ch, gap
end

local function paint_card(it, f)
  local face, r = g.face[it.i], px(8)
  if face == E.DOWN then
    c.fill(it.x, it.y, it.w, it.h, "black", r)
    c.rect(it.x + px(5), it.y + px(5), it.w - px(10), it.h - px(10), {width = px(2), radius = px(5), ink = "white"})
    if f then K.ring(it.x, it.y, it.w, it.h, true) end
    return
  end
  c.rect(it.x, it.y, it.w, it.h, {width = face == E.UP and px(4) or 1, radius = r, ink = face == E.UP and "black" or "dark"})
  local scale = math.max(1, math.min(it.w, it.h) * 6 // 10 // 8)
  c.bitmap(SYM[g.deck[it.i]], 8, 8, it.x + (it.w - 8 * scale) // 2, it.y + (it.h - 8 * scale) // 2, {scale = scale})
  if f then K.ring(it.x, it.y, it.w, it.h) end
end

local function paint_status(it)
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, "步数 " .. g.moves .. "     已配对 " .. g.found .. " / " .. #g.deck // 2,
         {font = "title", w = it.w, align = "center"})
end

local function won()
  g.done = true
  local stars = E.rating(g)
  local r = st.rec[st.size] or {moves = g.moves, wins = 0, stars = 0}
  local better = r.wins == 0 or g.moves < r.moves
  r.moves, r.wins, r.stars = math.min(r.moves, g.moves), r.wins + 1, math.max(r.stars, stars)
  st.rec[st.size] = r
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "全部配对！", cancel = leave,
           text = g.moves .. " 步，用时 " .. K.clock(g.ms // 1000) .. "，评价 " .. stars .. " / 3 星" .. (better and "。新记录！" or "。"),
           buttons = {{text = "返回", on = leave}, {text = "再来一局", primary = true, on = function() new_game() end}}}
end

local function flip(i)
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 60000)
  last = now
  local result, changed = E.flip(g, i)
  local list = {status}
  for _, j in ipairs(changed) do list[#list + 1] = cards[j] end
  K.repaint(list)
  if result == "won" then won() else save() end
end

Game.title = "记忆配对"
Game.draw = function()
  local x0, y0, cw, ch, gap = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(8), paint = paint_status}
  for i = 1, #g.deck do
    local r, col = (i - 1) // g.cols, (i - 1) % g.cols
    cards[i] = K.add{id = "card", idx = i, i = i, x = x0 + col * (cw + gap), y = y0 + r * (ch + gap), w = cw, h = ch,
                     paint = paint_card, on = function(it) flip(it.i) end}
  end
  K.button{id = "restart", x = K.cx, y = K.bottom - K.btn_h, w = K.cw, text = "重开一局", on = function()
    K.dialog{title = "重开一局？", text = "这一局的进度会清除。",
             buttons = {{text = "取消"}, {text = "重开", primary = true, on = function() new_game() end}}}
  end}
end

local function help()
  return K.help("规则", {
    "卡片背面向上。每次翻开两张：图案相同就留在桌上，不同就记住两张的位置。",
    "两张不同的卡片会一直亮着，直到你点下一张时才翻回去，不限时间。",
    "步数越短评价越高：每对只翻一次就是满分。三种卡片数分别记录最短步数。",
    K.KEYS,
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for i, s in ipairs(SIZES) do
      local r = st.rec[i]
      rows[i] = {text = s[2] .. " · " .. s[3] .. " 对", sub = r and ("完成 " .. r.wins .. " 局 · 最好 " .. r.stars .. " 星") or "还没有完成",
                 detail = r and (r.moves .. " 步") or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

-- Home card: the table in progress (or a sample with a few cards turned) and the records of the chosen deck.
local function mini_card(face, sym, x, y, w, h)
  local r = math.max(2, w // 8)
  if face == E.DOWN then
    c.fill(x, y, w, h, "black", r)
    local i = math.max(2, w // 10)
    if w >= px(24) then c.rect(x + i, y + i, w - 2 * i, h - 2 * i, {width = 1, radius = math.max(1, r - i), ink = "white"}) end
    return
  end
  c.rect(x, y, w, h, {width = face == E.UP and math.max(2, px(3)) or 1, radius = r, ink = face == E.UP and "black" or "dark"})
  local scale = math.max(1, math.min(w, h) * 6 // 10 // 8)
  c.bitmap(SYM[sym], 8, 8, x + (w - 8 * scale) // 2, y + (h - 8 * scale) // 2, {scale = scale})
end

local function home_card(x, y, w, h)
  local live = g and not g.done
  local rows, cols
  if live then rows, cols = g.rows, g.cols
  else
    local s = E.SIZES[SIZES[st.size][1]]
    rows, cols = s.rows, s.cols
  end
  local n = rows * cols
  local r = st.rec[st.size]
  K.card(x, y, w, h, function(bx, by, bw, bh)
    local gap = math.max(2, px(4))
    local cw = math.min((bw - gap * (cols - 1)) // cols, ((bh - gap * (rows - 1)) // rows) * 3 // 4)
    local ch = cw * 4 // 3
    local x0 = bx + (bw - cw * cols - gap * (cols - 1)) // 2
    local y0 = by + (bh - ch * rows - gap * (rows - 1)) // 2
    for i = 1, n do
      local face, sym
      if live then face, sym = g.face[i], g.deck[i]
      else
        -- A sample table: one found pair, one card up, the rest face down.
        sym = (i * 7) % (n // 2) + 1
        face = (i == 2 or i == n - 1) and E.DONE or (i == cols + 2 and E.UP) or E.DOWN
        if face == E.DONE then sym = 4 end
      end
      mini_card(face, sym, x0 + ((i - 1) % cols) * (cw + gap), y0 + ((i - 1) // cols) * (ch + gap), cw, ch)
    end
  end, {{r and tostring(r.moves) or "-", SIZES[st.size][2] .. " 最少步数"}, {(r and r.stars or 0) .. "/3", "最好评价"},
        {tostring(r and r.wins or 0), "完成局数"}})
end

Home.title = "记忆配对"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local labels = {}
  for i, s in ipairs(SIZES) do labels[i] = s[2] end
  K.menu{
    cont = g and not g.done and ("继续 · 已配对 " .. g.found .. " / " .. #g.deck // 2),
    on_cont = function() last = bobo.time.ms(); K.go(Game) end,
    on_new = function() new_game(); K.go(Game) end,
    card = home_card,
    settings = {{label = "卡片数", labels = labels, sel = st.size, id = "size",
                 pick = function(i) st.size = i; save(); K.render() end}},
    rows = {{id = "records", text = "记录", on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    local s = bobo.state.get("g")
    g = s and E.decode(s)
    if g then g.ms = tonumber(bobo.state.get("ms")) end
    last = bobo.time.ms()
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
