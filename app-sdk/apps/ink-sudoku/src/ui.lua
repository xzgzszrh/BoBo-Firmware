-- ink-sudoku: 数独 (engine: apps/sudoku/engine.lua — unique solutions, graded levels, notes).
-- Pages: home (continue / new / level / records / help) -> making (generator in timer slices) -> game.
-- Game: tap a cell, then a digit. Keys: up / down walk the empty cells, long down opens the digit row
-- (up / down pick, long down enters), long up closes it.
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

local LEVELS = {{"easy", "入门"}, {"medium", "进阶"}, {"hard", "高手"}}
local st = {level = 1, rec = {}}  -- rec[level] = {wins=, ms=}
local g, rng, last, gen, mode
local Game, Home, Making = {}, {}, {}
local grid, status, pad = nil, nil, {}

-- A game is five values (each under the 2048-byte limit): grids as 81 digits, notes as 243 hex digits.
local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then
    local u = {}
    for k, x in ipairs(g.undo) do u[k] = x[1] .. "," .. x[2] .. "," .. x[3] end
    bobo.state.set("gp", E.encode(g.puzzle))
    bobo.state.set("gs", E.encode(g.solution))
    bobo.state.set("gc", E.encode(g.cells))
    bobo.state.set("gn", E.encode_notes(g.notes))
    K.save("g", {level = g.level, ms = g.ms, hints = g.hints, sel = g.sel, pen = g.pen, undo = table.concat(u, ";")})
  else
    bobo.state.delete("g")
  end
end

local function load()
  local m = K.load("g")
  if not m then return nil end
  m.puzzle, m.solution = E.decode(bobo.state.get("gp")), E.decode(bobo.state.get("gs"))
  m.cells, m.notes = E.decode(bobo.state.get("gc")), E.decode_notes(bobo.state.get("gn"))
  local u = {}
  for i, v, n in m.undo:gmatch("(%d+),(%d+),(%d+)") do u[#u + 1] = {tonumber(i), tonumber(v), tonumber(n)} end
  m.undo = u
  return m
end

local function count_empty()
  local k = 0
  for i = 1, 81 do if g.cells[i] == 0 then k = k + 1 end end
  return k
end

local function peers(i)
  local t = {}
  for _, u in ipairs(E.units()) do
    for _, j in ipairs(u) do
      if j == i then
        for _, k in ipairs(u) do t[#t + 1] = k end
        break
      end
    end
  end
  return t
end

local function tick()
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 60000)
  last = now
end

local function geo()
  local top = K.top + K.lh.title + px(16)
  local bottom = K.bottom - 3 * K.btn_h - 2 * K.gap - px(16)
  local cell = math.min(K.cw, bottom - top) // 9
  local side = cell * 9
  return K.x0 + (K.w - side) // 2, top + (bottom - top - side) // 2, cell, side
end

local function paint_grid(it)
  local x0, y0, cell = it.x, it.y, it.cell
  local bad = E.conflicts(g.cells)
  for i = 1, 81 do
    local r, col = (i - 1) // 9, (i - 1) % 9
    local x, y = x0 + col * cell, y0 + r * cell
    local v, on = g.cells[i], g.sel == i
    if on then c.fill(x + 2, y + 2, cell - 3, cell - 3, "black") end
    local ink = on and "white" or "black"
    if v ~= 0 then
      local given = g.puzzle[i] ~= 0
      local font = given and "digits" or "title"
      c.text(x, y + (cell - K.lh[font]) // 2, tostring(v), {font = font, bold = not given, w = cell, align = "center", ink = ink})
      if bad[i] then c.fill(x + cell - px(12), y + px(4), px(8), px(8), ink) end
    elseif g.notes[i] ~= 0 then
      local s = cell // 3
      for _, d in ipairs(E.digits_of(g.notes[i])) do
        local nx, ny = x + ((d - 1) % 3) * s, y + ((d - 1) // 3) * s
        c.text(nx, ny + (s - K.lh.small) // 2, tostring(d), {font = "small", w = s, align = "center", ink = ink})
      end
    end
  end
  for k = 0, 9 do
    local w = k % 3 == 0 and px(3) or 1
    c.fill(x0 + k * cell - w // 2, y0, w, cell * 9 + 1, "black")
    c.fill(x0, y0 + k * cell - w // 2, cell * 9 + 1, w, "black")
  end
end

local function paint_status(it)
  local text = LEVELS[g.level][2] .. " · 还剩 " .. count_empty() .. " 格" .. (g.hints > 0 and (" · 提示 " .. g.hints) or "")
  if g.pen then text = text .. " · 笔记" end
  c.text(it.x, it.y + (it.h - K.lh.title) // 2, text, {font = "title", w = it.w, align = "center"})
end

local function solved()
  g.done = true
  local r = st.rec[g.level] or {wins = 0, ms = g.ms}
  local fast = r.wins == 0 or g.ms < r.ms
  r.wins, r.ms = r.wins + 1, math.min(r.ms, g.ms)
  st.rec[g.level] = r
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "完成！", cancel = leave,
           text = LEVELS[g.level][2] .. "，用时 " .. K.clock(g.ms // 1000) .. (fast and "，最快记录！" or "") ..
                  (g.hints > 0 and ("（提示 " .. g.hints .. " 次）") or ""),
           buttons = {{text = "返回", on = leave}, {text = "下一题", primary = true, on = function() return Home.new() end}}}
end

local function set(i, v, note)
  if g.puzzle[i] ~= 0 then return end
  tick()
  g.undo[#g.undo + 1] = {i, g.cells[i], g.notes[i]}
  if #g.undo > 40 then table.remove(g.undo, 1) end
  if note then
    g.notes[i] = v == 0 and 0 or g.notes[i] ~ (1 << (v - 1))
  else
    g.cells[i] = v
    if v ~= 0 then
      g.notes[i] = 0
      -- The digit leaves the notes of its row, column and box.
      local bit = ~(1 << (v - 1))
      for _, j in ipairs(peers(i)) do g.notes[j] = g.notes[j] & bit end
    end
  end
  K.repaint({grid, status})
  if count_empty() == 0 and E.is_solved(g.cells) then return solved() end
  save()
end

-- Next / previous cell that is not a given, from the selection.
local function walk(d)
  local i = g.sel or (d > 0 and 0 or 82)
  for _ = 1, 81 do
    i = (i - 1 + d) % 81 + 1
    if g.puzzle[i] == 0 and g.cells[i] == 0 then g.sel = i; return end
  end
end

Game.title = "数独"
Game.draw = function()
  local x0, y0, cell, side = geo()
  status = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + px(6), paint = paint_status}
  grid = K.add{id = "grid", x = x0, y = y0, w = side + 1, h = side + 1, cell = cell, paint = paint_grid}
  -- Three rows of finger-sized keys: 1-5, 6-9 + clear, tools.
  local y = K.bottom - 3 * K.btn_h - 2 * K.gap
  local rows = {{}, {}}
  for d = 1, 9 do
    local row = rows[d <= 5 and 1 or 2]
    row[#row + 1] = {id = "digit", idx = d, text = tostring(d), font = "title", on = function()
      if g.sel then set(g.sel, d, g.pen) end
      if mode == "pad" then mode = nil; K.set_focus(nil); K.repaint(pad) end
    end}
  end
  rows[2][5] = {id = "erase", text = "清除", on = function() if g.sel then set(g.sel, 0) end end}
  pad = K.buttons(K.cx, y, K.cw, K.btn_h, rows[1])
  for _, b in ipairs(K.buttons(K.cx, y + K.btn_h + K.gap, K.cw, K.btn_h, rows[2])) do pad[#pad + 1] = b end
  K.buttons(K.cx, y + 2 * (K.btn_h + K.gap), K.cw, K.btn_h, {
    {id = "pen", text = "笔记", sel = g.pen, on = function() g.pen = not g.pen; save(); K.render() end},
    {id = "undo", text = "撤销", on = function()
      local u = table.remove(g.undo)
      if u then g.cells[u[1]], g.notes[u[1]], g.sel = u[2], u[3], u[1]; save(); K.repaint({grid, status}) end
    end},
    {id = "hint", text = "提示", on = function()
      -- The selected cell if it is empty or wrong, else the next such cell.
      local s = g.sel or 1
      for k = 0, 80 do
        local i = (s - 1 + k) % 81 + 1
        if g.cells[i] ~= g.solution[i] then
          g.sel, g.hints = i, g.hints + 1
          return set(i, g.solution[i])
        end
      end
    end},
  })
end
Game.key = function(_, e)
  if mode == "pad" then
    if e.long and e.key == "up" then mode = nil; K.set_focus(nil); K.repaint(pad); return true end
    return false
  end
  if e.long then
    if e.key == "down" and g.sel then
      mode = "pad"
      K.set_focus(pad[1].n)
      K.repaint(pad)
      return true
    end
    return false
  end
  walk(e.key == "up" and -1 or 1)
  K.repaint({grid})
  return true
end

local function grid_tap(it, x, y)
  local col, r = (x - it.x) // it.cell, (y - it.y) // it.cell
  if col < 0 or col > 8 or r < 0 or r > 8 then return end
  g.sel = r * 9 + col + 1
  K.repaint({grid})
end

Making.title = "数独"
Making.draw = function()
  c.text(K.cx, K.top + px(120), "正在出题……", {font = "title", bold = true, w = K.cw, align = "center"})
  c.text(K.cx, K.top + px(170), LEVELS[st.level][2] .. "：每题只有一个解", {font = "body", ink = "dark", w = K.cw, align = "center"})
end

local function step()
  if K.page() ~= Making then gen = nil; return end
  while not gen:step() do
    -- About a fifth of the 5 M instruction budget per slice, then yield to input and refresh.
    if bobo.budget().used > 1000000 then K.after(0, step); return end
  end
  local r = gen.result
  gen = nil
  g = {level = st.level, puzzle = r.puzzle, solution = r.solution, cells = {}, notes = {}, undo = {}, ms = 0, hints = 0}
  for i = 1, 81 do g.cells[i], g.notes[i] = r.puzzle[i], 0 end
  last, mode = bobo.time.ms(), nil
  bobo.log("puzzle " .. r.level .. " clues " .. r.clues .. " steps " .. r.steps)
  save()
  K.replace(Game)
end

function Home.new()
  gen = E.generator(rng, LEVELS[st.level][1])
  if K.page() == Home then K.go(Making) else K.replace(Making) end
  K.after(0, step)
  return true
end

local function help()
  return K.help("规则", {
    "在空格里填 1 到 9，让每一行、每一列和每个 3×3 小方块里 1 到 9 都只出现一次。每题都只有一个解。",
    "点一个空格，再点下面的数字。打开“笔记”后点数字是记下候选数，再点一次去掉。填对的数会自动从同行、同列、同块的笔记里划掉。",
    "右上角有小黑块的数和别的数重复了。“提示”会把选中的格子填对；它已经对了就找下一个空格或错格。",
    "按键：上 / 下键在空格之间移动；长按下键打开数字行，上 / 下选数，长按下键填入；长按上键收起数字行。",
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    local rows = {}
    for i, l in ipairs(LEVELS) do
      local r = st.rec[i]
      rows[i] = {text = l[2], sub = r and ("完成 " .. r.wins .. " 题") or "还没有完成",
                 detail = r and ("最快 " .. K.clock(r.ms // 1000)) or "-", on = function() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

-- Home card: the puzzle in progress (or a sample) and the fastest time of each level.
local SAMPLE = "530070000600195000098000060800060003400803001700020006060000280000419005000080079"
local function home_card(x, y, w, h)
  local live = g and not g.done
  local stats = {}
  for i, l in ipairs(LEVELS) do
    local r = st.rec[i]
    stats[i] = {r and K.clock(r.ms // 1000) or "--:--", l[2] .. " 最快"}
  end
  K.card(x, y, w, h, function(bx, by, bw, bh)
    local cell = math.min(bw, bh) // 9
    local side = cell * 9
    local x0, y0 = bx + (bw - side) // 2, by + (bh - side) // 2
    local font = (K.lh.body <= cell - 2 and "body") or (K.lh.small <= cell and "small") or nil
    for i = 1, 81 do
      local v, given
      if live then v, given = g.cells[i], g.puzzle[i] ~= 0 else v, given = tonumber(SAMPLE:sub(i, i)), true end
      if v ~= 0 then
        local cx, cy = x0 + ((i - 1) % 9) * cell, y0 + ((i - 1) // 9) * cell
        if not given then c.fill(cx + 2, cy + 2, cell - 3, cell - 3, "light") end
        if font then
          c.text(cx, cy + (cell - K.lh[font]) // 2, tostring(v), {font = font, bold = not given, w = cell, align = "center"})
        else
          local d = math.max(2, cell // 3)
          c.fill(cx + (cell - d) // 2, cy + (cell - d) // 2, d, d, "black", d // 2)
        end
      end
    end
    for k = 0, 9 do
      local lw = k % 3 == 0 and math.max(2, px(2)) or 1
      c.fill(x0 + k * cell - lw // 2, y0, lw, side + 1, "black")
      c.fill(x0, y0 + k * cell - lw // 2, side + 1, lw, "black")
    end
  end, stats)
end

Home.title = "数独"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  local labels = {}
  for i, l in ipairs(LEVELS) do labels[i] = l[2] end
  K.menu{
    cont = g and not g.done and ("继续  " .. LEVELS[g.level][2] .. " · 还剩 " .. count_empty() .. " 格"),
    on_cont = function() last = bobo.time.ms(); K.go(Game) end,
    new = "新题",
    on_new = Home.new,
    card = home_card,
    settings = {{label = "级别", labels = labels, sel = st.level, id = "level",
                 pick = function(i) st.level = i; save(); K.render() end}},
    rows = {{id = "records", text = "记录", on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    g = load()
    last = bobo.time.ms()
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = function(e)
    -- Taps on the grid arrive as actions on region "grid" with the touch point.
    if e.type == "action" and e.id == "grid" and not K.modal() then return grid_tap(grid, e.x, e.y) end
    K.event(e)
  end,
  stop = function()
    if g and not g.done then tick() end
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
