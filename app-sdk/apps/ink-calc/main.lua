-- main.lua: bundled from the app's Lua files (edit those, not this one).

-- ==== kit.lua ====
local kit = (function()
-- kit.lua: the shared page / focus / refresh layer of the ink-* light apps (API 7+).
-- Bundled into every app as `K` (src/bundle.json). One visual language:
--   title bar: back chevron (tap = previous page; on the first page = exit), bold title, touch tools on the right,
--   2 px rule. Buttons: 2 px outline; primary / selected = black fill, white bold text. Rows: text left, detail right,
--   dotted separator. Key focus (only after a key press): an inner ring on buttons, inverse on rows.
-- Touch first. Direction keys move focus. A delivered short confirm activates; long down/up are legacy activate/back.
-- A right swipe that starts outside the system's 5 % back zone = back one page (games may take swipes themselves).
-- Refresh: page changes commit the page (fast), focus moves and item updates commit only the items' rectangles,
-- start / redraw / results ask for a ghost-clearing "half".
local K = {}
local c, ui = bobo.canvas, bobo.ui
local scr = bobo.screen()
local S = scr.scale
local function px(n) return math.floor(n * S + 0.5) end
K.px, K.c, K.scr = px, c, scr
K.lh = scr.line_h
K.x0, K.w = scr.safe.x, scr.safe.w
K.y0 = scr.safe.y + scr.status_h
K.y1 = scr.safe.y + scr.safe.h
K.m = px(20)
K.bar_h = scr.line_h.title + px(30)
K.row_h = math.max(px(66), scr.line_h.body + scr.line_h.small + px(22))
K.btn_h = px(62)
K.gap = px(10)
K.top = K.y0 + K.bar_h + px(14)
K.bottom = K.y1 - px(14)
K.cx = K.x0 + K.m
K.cw = K.w - 2 * K.m
K.r = px(12)

local stack, items, timers = {}, {}, {}
local focus, keymode, modal = nil, false, nil

-- ---------------------------------------------------------------- storage
local function enc(v, out)
  local t = type(v)
  if t == "number" then
    out[#out + 1] = "#" .. (math.type(v) == "integer" and tostring(v) or string.format("%.17g", v)) .. ";"
  elseif t == "string" then
    out[#out + 1] = "$" .. #v .. ":" .. v
  elseif t == "boolean" then
    out[#out + 1] = v and "T" or "F"
  else
    out[#out + 1] = "{"
    for k, x in pairs(v) do enc(k, out); enc(x, out) end
    out[#out + 1] = "}"
  end
  return out
end
local function dec(s, i)
  local t = s:sub(i, i)
  if t == "#" then
    local j = s:find(";", i, true)
    return tonumber(s:sub(i + 1, j - 1)), j + 1
  elseif t == "$" then
    local j = s:find(":", i, true)
    local n = tonumber(s:sub(i + 1, j - 1))
    return s:sub(j + 1, j + n), j + n + 1
  elseif t == "T" or t == "F" then
    return t == "T", i + 1
  end
  local r, k, v = {}, nil, nil
  i = i + 1
  while s:sub(i, i) ~= "}" do
    k, i = dec(s, i)
    v, i = dec(s, i)
    r[k] = v
  end
  return r, i + 1
end
function K.enc(v) return table.concat(enc(v, {})) end
function K.dec(s) return (dec(s, 1)) end
function K.save(key, v) return bobo.state.set(key, K.enc(v)) end
function K.load(key)
  local s = bobo.state.get(key)
  return s and K.dec(s)
end

-- ---------------------------------------------------------------- time
function K.today()
  local now = bobo.time.now()
  return now and (now + bobo.time.tz()) // 86400
end
function K.after(ms, fn)
  local id = bobo.timer.after(ms)
  timers[id] = fn
  return id
end
function K.cancel(id)
  if id then timers[id] = nil; bobo.timer.cancel(id) end
end
function K.clock(sec)
  return string.format("%d:%02d", sec // 60, sec % 60)
end

-- ---------------------------------------------------------------- drawing
-- Centered text inside a box, font picked by the caller.
function K.label(x, y, w, h, s, font, bold, ink)
  if c.measure(s, font or "body", bold) > w then bobo.log("FIT " .. s) end
  c.text(x, y + (h - K.lh[font or "body"]) // 2, s, {font = font or "body", bold = bold, ink = ink, w = w, align = "center"})
end
function K.wrap(s, w, font) return ui.wrap(s, w, font or "body") end
function K.ring(x, y, w, h, white)
  local i = px(4)
  c.rect(x + i, y + i, w - 2 * i, h - 2 * i, {width = px(3), radius = math.max(0, K.r - i), ink = white and "white" or "black"})
end

-- ---------------------------------------------------------------- items
-- it = {x, y, w, h, paint = function(it, focused), on = function(it), hold = function(it) | nil,
--       id = region id (default "k"), idx = region index (default: its focus order)}
-- Without `on` an item is passive (a status line, a board the page drives itself): keys never focus it.
local byid = {}
function K.add(it)
  if not it.on then it.on, it.passive = function() end, true end
  local n = #items + 1
  items[n] = it
  it.n = n
  local rid, ridx = it.id or "k", it.id and (it.idx or 0) or n
  byid[rid .. "#" .. ridx] = it
  ui.region(rid, it.x, it.y, it.w, it.h, ridx)
  if it.y + it.h > K.y1 or it.x + it.w > K.x0 + K.w then bobo.log("OFF " .. (it.text or rid)) end
  for k = 1, n - 1 do
    local o = items[k]
    if it.x < o.x + o.w and o.x < it.x + it.w and it.y < o.y + o.h and o.y < it.y + it.h then
      bobo.log("OVERLAP " .. (it.text or rid) .. " / " .. (o.text or o.id or "k"))
    end
  end
  it.paint(it, n == focus)
  return it
end
function K.repaint(list)
  local rects = {}
  for _, it in ipairs(list) do
    c.fill(it.x, it.y, it.w, it.h, "white")
    it.paint(it, it.n == focus)
    rects[#rects + 1] = {it.x, it.y, it.w, it.h}
  end
  if #rects > 16 then
    -- The host takes at most 16 rectangles: send their union instead.
    local x0, y0, x1, y1 = math.huge, math.huge, 0, 0
    for _, r in ipairs(rects) do
      x0, y0 = math.min(x0, r[1]), math.min(y0, r[2])
      x1, y1 = math.max(x1, r[1] + r[3]), math.max(y1, r[2] + r[4])
    end
    rects = {{x0, y0, x1 - x0, y1 - y0}}
  end
  c.commit{rects = rects, mode = "fast"}
end
function K.focused() return focus and items[focus] end

local function paint_button(it, f)
  local fill = it.primary or it.on_state
  if fill then
    c.fill(it.x, it.y, it.w, it.h, "black", K.r)
  else
    c.rect(it.x, it.y, it.w, it.h, {width = px(2), radius = K.r})
  end
  if it.dim then c.rect(it.x, it.y, it.w, it.h, {width = px(2), radius = K.r, ink = "light"}) end
  K.label(it.x, it.y, it.w, it.h, it.text, it.font, fill or it.bold, fill and "white" or (it.dim and "dark" or nil))
  if f then K.ring(it.x, it.y, it.w, it.h, fill) end
end
K.paint_button = paint_button
-- Button: K.button{x=, y=, w=, h=, text=, on=, primary=, sel=, font=, hold=}
function K.button(o)
  o.h = o.h or K.btn_h
  o.on_state = o.sel
  o.paint = o.paint or paint_button
  return K.add(o)
end
-- A row of equal buttons across [x, x + w): specs = {{text=, on=, sel=, primary=}, ...}
function K.buttons(x, y, w, h, specs, font)
  local n, g = #specs, K.gap
  local bw = (w - g * (n - 1)) // n
  local out = {}
  for i, s in ipairs(specs) do
    s.x, s.y, s.h, s.font = x + (i - 1) * (bw + g), y, h, s.font or font
    s.w = i == n and x + w - s.x or bw
    out[i] = K.button(s)
  end
  return out
end
-- Segmented choice: labels, selected index, pick(i).
function K.seg(x, y, w, h, labels, sel, pick, font, id)
  local specs = {}
  for i, l in ipairs(labels) do specs[i] = {text = l, sel = i == sel, id = id, idx = i, on = function() pick(i) end} end
  return K.buttons(x, y, w, h, specs, font)
end

local function paint_row(it, f)
  local x, y, w, h = it.x, it.y, it.w, it.h
  local ink = f and "white" or nil
  if f then c.fill(x, y, w, h, "black") end
  local tx = x + px(12)
  local right = x + w - px(12)
  if it.check ~= nil then
    local b = px(30)
    local by = y + (h - b) // 2
    if it.check then
      c.fill(tx, by, b, b, f and "white" or "black", px(6))
      c.line(tx + b // 5, by + b // 2, tx + b * 2 // 5, by + b * 3 // 4, {width = px(4), ink = f and "black" or "white"})
      c.line(tx + b * 2 // 5, by + b * 3 // 4, tx + b * 4 // 5, by + b // 4, {width = px(4), ink = f and "black" or "white"})
    else
      c.rect(tx, by, b, b, {width = px(3), radius = px(6), ink = ink})
    end
    tx = tx + b + px(14)
  end
  if it.chevron then
    local cx, cy, a = right - px(6), y + h // 2, px(9)
    c.line(cx - a, cy - a, cx, cy, {width = px(3), ink = ink})
    c.line(cx - a, cy + a, cx, cy, {width = px(3), ink = ink})
    right = right - px(28)
  end
  local dw = 0
  if it.detail then
    dw = c.measure(it.detail, "body") + px(8)
    c.text(right - dw, y + (h - K.lh.body) // 2, it.detail, {font = "body", ink = ink or "black", w = dw, align = "right"})
  end
  if c.measure(it.text, "body", it.bold) > right - dw - tx then bobo.log("FIT " .. it.text) end
  if it.sub then
    local th = K.lh.body + K.lh.small + px(4)
    local ty = y + (h - th) // 2
    c.text(tx, ty, it.text, {font = "body", bold = it.bold, ink = ink, w = right - dw - tx, align = "left"})
    c.text(tx, ty + K.lh.body + px(4), it.sub, {font = "small", ink = ink, w = right - dw - tx, align = "left"})
  else
    c.text(tx, y + (h - K.lh.body) // 2, it.text, {font = "body", bold = it.bold, ink = ink, w = right - dw - tx, align = "left"})
  end
  if not f then c.line(x, y + h - 1, x + w, y + h - 1, {width = 1, ink = "dark"}) end
end
-- Row: K.row{y=, text=, sub=, detail=, on=, hold=, check=, chevron=, bold=}
function K.row(o)
  o.x, o.w, o.h = o.x or K.cx, o.w or K.cw, o.h or K.row_h
  o.paint = paint_row
  return K.add(o)
end

-- Rows with paging between y and y1 (pager buttons at the bottom when needed). p.first keeps the page.
function K.list(p, rows, y, y1, empty)
  local rh = K.row_h
  local per = (y1 - y) // rh
  if #rows == 0 and empty then
    c.text(K.cx, y + px(24), empty, {font = "body", ink = "dark", w = K.cw, align = "center"})
  end
  if #rows > per then per = (y1 - y - K.btn_h - K.gap) // rh end
  p.first = math.max(1, math.min(p.first or 1, #rows - (#rows - 1) % per))
  for i = p.first, math.min(#rows, p.first + per - 1) do
    local r = rows[i]
    r.y = y
    K.row(r)
    y = y + rh
  end
  if #rows > per then
    local pages, cur = (#rows + per - 1) // per, (p.first - 1) // per + 1
    local by = y1 - K.btn_h
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {text = "上一页", dim = cur == 1, on = function() if cur > 1 then p.first = p.first - per; K.render() end end},
      {text = cur .. " / " .. pages, paint = function(it) K.label(it.x, it.y, it.w, it.h, it.text, "body") end, on = function() end},
      {text = "下一页", dim = cur == pages, on = function() if cur < pages then p.first = p.first + per; K.render() end end},
    })
    p.flip = function(d)
      local f = p.first + d * per
      if f >= 1 and f <= #rows then p.first = f; K.render() end
    end
  else
    p.flip = nil
  end
  return y
end

-- Big numbers: the largest digit font (only space, 0-9 : . % / - + ·) whose line fits h and every value fits w.
function K.num_font(h, w, values)
  for _, f in ipairs({"digits_large", "digits", "title"}) do
    local ok = K.lh[f] <= h
    for _, v in ipairs(values) do if ok and c.measure(v, f) > w then ok = false end end
    if ok then return f end
  end
  return "body"
end

-- Record card: a framed panel with a picture of the game (preview(x, y, w, h) paints inside that box) and up to
-- four numbers stats = {{value, label}, ...}. Wide cards put the numbers in rows beside the picture; tall cards
-- (4.7") put them in columns under it. The picture and the number font grow with the room.
function K.card(x, y, w, h, preview, stats)
  c.rect(x, y, w, h, {width = px(2), radius = K.r})
  local p = px(14)
  local ix, iy, iw, ih = x + p, y + p, w - 2 * p, h - 2 * p
  local n = #stats
  local col_h = K.lh.digits_large + K.lh.small + px(12)
  local side_h = math.min(ih, iw // 2)                     -- picture beside the numbers
  local side_v = math.min(ih - col_h - p, iw)               -- picture above them
  if n == 0 then
    preview(ix, iy, iw, ih)
  elseif side_v > side_h then
    preview(ix, iy, iw, ih - col_h - p)
    local cy = y + h - p - col_h
    c.fill(ix, cy - p // 2, iw, 1, "dark")
    local cw = iw // n
    local vals = {}
    for i, s in ipairs(stats) do vals[i] = s[1] end
    local f = K.num_font(col_h - K.lh.small - px(10), cw - px(8), vals)
    local ty = cy + (col_h - K.lh[f] - K.lh.small - px(4)) // 2
    for i, s in ipairs(stats) do
      local sx = ix + (i - 1) * cw
      c.text(sx, ty, s[1], {font = f, w = cw, align = "center"})
      c.text(sx, ty + K.lh[f] + px(4), s[2], {font = "small", ink = "dark", w = cw, align = "center"})
    end
  else
    preview(ix, iy, side_h, ih)
    local sx = ix + side_h + p
    local sw = ix + iw - sx
    local rh = ih // n
    for i, s in ipairs(stats) do
      local ry = iy + (i - 1) * rh
      local lw = c.measure(s[2], "small") + px(8)
      local f = K.num_font(rh - px(4), sw - lw, {s[1]})
      c.text(sx, ry + (rh - K.lh.small) // 2, s[2], {font = "small", ink = "dark", w = lw})
      c.text(sx + lw, ry + (rh - K.lh[f]) // 2, s[1], {font = f, w = sw - lw, align = "right"})
      if i < n then c.fill(sx, ry + rh - 1, sw, 1, "dark") end
    end
  end
end

-- Mini board for previews: cols x rows square cells centred in the box; cell(i, x, y, s) paints cell i (1-based).
-- Returns the cell size and the board's x, y, w, h.
function K.mini_grid(x, y, w, h, cols, rows, cell, gap)
  local s = math.min((w - gap * (cols - 1)) // cols, (h - gap * (rows - 1)) // rows)
  local bw, bh = s * cols + gap * (cols - 1), s * rows + gap * (rows - 1)
  local x0, y0 = x + (w - bw) // 2, y + (h - bh) // 2
  for i = 1, cols * rows do
    local r, col = (i - 1) // cols, (i - 1) % cols
    cell(i, x0 + col * (s + gap), y0 + r * (s + gap), s)
  end
  return s, x0, y0, bw, bh
end

-- A game's first page: o = {cont = "继续 …" | nil, on_cont=, new = "新一局", on_new=,
--   settings = {{label=, labels=, sel=, pick=, id=}, ...}, rows = {{id=, text=, detail=, on=}, ...},
--   card = function(x, y, w, h) | nil}
-- With a card the page fills the screen: the card (usually K.card: a preview and records) takes the free height at
-- the top, the main buttons grow with it, settings and rows end at the bottom.
function K.menu(o)
  local y, bh = K.top, K.btn_h + px(10)
  if o.card then
    local nb = o.cont and 2 or 1
    local fixed = nb * bh + (nb - 1) * K.gap + px(22) + px(6) + #(o.rows or {}) * K.row_h
    if o.cycles then fixed = fixed + #o.cycles * K.row_h + px(16) end
    fixed = fixed + #(o.settings or {}) * (K.lh.body + px(8) + K.btn_h + px(18))
    local free = K.bottom - K.top - fixed - px(18)
    if free >= px(110) then
      local grow = math.min(px(16), math.max(0, free - px(200)) // 8)
      bh = bh + grow
      free = free - nb * grow
      o.card(K.cx, y, K.cw, free)
      y = y + free + px(18)
    end
  end
  if o.cont then
    K.button{id = "continue", x = K.cx, y = y, w = K.cw, h = bh, primary = true, font = "title", text = o.cont, on = o.on_cont}
    y = y + bh + K.gap
  end
  K.button{id = "new", x = K.cx, y = y, w = K.cw, h = bh, primary = not o.cont, font = "title", text = o.new or "新一局",
           on = o.on_new}
  y = y + bh + px(22)
  for _, s in ipairs(o.cycles or {}) do
    -- A compact setting: one row, tap for the next choice.
    K.row{id = s.id, y = y, text = s.label, detail = s.labels[s.sel], on = function() s.pick(s.sel % #s.labels + 1) end}
    y = y + K.row_h
  end
  if o.cycles then y = y + px(16) end
  for _, s in ipairs(o.settings or {}) do
    c.text(K.cx, y, s.label, {font = "body", ink = "dark"})
    y = y + K.lh.body + px(8)
    K.seg(K.cx, y, K.cw, K.btn_h, s.labels, s.sel, s.pick, s.font, s.id)
    y = y + K.btn_h + px(18)
  end
  y = y + px(6)
  for _, r in ipairs(o.rows or {}) do
    r.y, r.chevron = y, true
    K.row(r)
    y = y + K.row_h
  end
  return y
end

-- Stepper: [−] value [+] in one line; returns the y under it.
function K.stepper(y, label, value, dec_fn, inc_fn)
  local bw = px(76)
  c.text(K.cx, y + (K.btn_h - K.lh.body) // 2, label, {font = "body"})
  local x2 = K.cx + K.cw - bw
  local vx = x2 - px(120)
  K.button{id = "dec", x = vx - bw, y = y, w = bw, text = "-", font = "title", on = dec_fn}
  K.label(vx, y, px(120), K.btn_h, value, "title", true)
  K.button{id = "inc", x = x2, y = y, w = bw, text = "+", font = "title", on = inc_fn}
  return y + K.btn_h + K.gap
end

-- ---------------------------------------------------------------- pages
-- page = {title=, draw=function(p), tools={{text=, on=}}, key=fn(p, e) -> handled, swipe=fn(p, e) -> handled,
--         tap=fn(p, e), root=bool}
local function chevron(x, y, h, ink)
  local a, cx, cy = px(11), x + px(26), y + h // 2
  c.line(cx + a // 2, cy - a, cx - a // 2, cy, {width = px(4), ink = ink})
  c.line(cx - a // 2, cy, cx + a // 2, cy + a, {width = px(4), ink = ink})
end
local function titlebar(p)
  local y, h = K.y0, K.bar_h
  local bw = h + px(6)
  chevron(K.x0 + px(4), y, h)
  ui.region("kb", K.x0, y, bw, h)
  local right = K.x0 + K.w - px(8)
  for i = #(p.tools or {}), 1, -1 do
    local t = p.tools[i]
    local tw = math.max(h, c.measure(t.text, "body", true) + px(24))
    right = right - tw
    c.rect(right + px(4), y + px(10), tw - px(8), h - px(20), {width = px(2), radius = px(8)})
    K.label(right, y, tw, h, t.text, "body", true)
    ui.region("kt", right, y, tw, h, i)
  end
  c.text(K.x0 + bw, y + (h - K.lh.title) // 2, p.title, {font = "title", bold = true, w = right - K.x0 - bw - px(8)})
  c.fill(K.x0, y + h - px(2), K.w, px(2), "black")
end

function K.render(mode)
  local p = stack[#stack]
  items, byid = {}, {}
  c.clear()
  if keymode and not focus then focus = p.focus or 1 end
  titlebar(p)
  p.draw(p)
  if focus and #items > 0 and focus > #items then
    focus = #items
    K.repaint({items[focus]})
  end
  if focus and items[focus] and items[focus].passive then
    -- Key focus lands on the first item that does something.
    local f = focus
    focus = nil
    for k = 0, #items - 1 do
      local j = (f - 1 + k) % #items + 1
      if not items[j].passive then focus = j; break end
    end
    if focus then items[focus].paint(items[focus], true) end
  end
  if #items == 0 then focus = nil end
  if modal then K.paint_modal() end
  c.commit{mode = mode or "fast"}
end
function K.go(p)
  stack[#stack + 1] = p
  focus = nil
  K.render()
  return true
end
function K.replace(p)
  stack[#stack] = p
  focus = nil
  K.render()
  return true
end
function K.open(pages, mode)
  stack = pages
  focus = nil
  K.render(mode or "half")
  return true
end
function K.back()
  if modal then
    local d = modal
    modal, focus = nil, nil
    if not (d.cancel and d.cancel()) then K.render() end
    return true
  end
  if #stack > 1 then
    stack[#stack] = nil
    focus = nil
    if stack[#stack].enter then stack[#stack].enter(stack[#stack]) end
    K.render()
    return true
  else
    bobo.exit()
  end
end
function K.page() return stack[#stack] end
function K.keymode() return keymode end
function K.set_focus(n) focus = n end

-- Help page from paragraphs; pages through long text.
function K.help(title, paras)
  local p = {title = title}
  p.draw = function()
    local lines = {}
    for _, para in ipairs(paras) do
      for _, l in ipairs(K.wrap(para, K.cw, "body")) do lines[#lines + 1] = l end
      lines[#lines + 1] = ""
    end
    local lh = K.lh.body + px(6)
    local y1 = K.bottom - K.btn_h - K.gap
    local per = (y1 - K.top) // lh
    p.first = p.first or 1
    local y = K.top
    for i = p.first, math.min(#lines, p.first + per - 1) do
      c.text(K.cx, y, lines[i], {font = "body"})
      y = y + lh
    end
    local more = p.first + per <= #lines
    K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
      {text = "上一页", dim = p.first == 1, on = function() if p.first > 1 then p.first = math.max(1, p.first - per); K.render() end end},
      {text = "下一页", dim = not more, on = function() if more then p.first = p.first + per; K.render() end end},
    })
    p.flip = function(d)
      local f = p.first + d * per
      if f >= 1 and f <= #lines then p.first = f; K.render() end
    end
  end
  return p
end
K.KEYS = "直接点选项，点左上角返回。上 / 下键移动焦点，有确定键时短按确定；也可长按下键确定，长按上键返回。"

-- ---------------------------------------------------------------- dialog
-- K.dialog{title=, text=, buttons={{text=, on=, primary=}, ...}}: a panel over the page; only its buttons respond.
function K.dialog(d)
  modal = d
  if keymode then focus = #d.buttons end
  K.paint_modal()
  c.commit{rects = {{d.x, d.y, d.w, d.h}}, mode = "fast"}
end
function K.paint_modal()
  local d = modal
  ui.clear_regions()
  items, byid = {}, {}
  local w = K.w - 2 * px(32)
  local tw = w - 2 * px(24)
  local lines = d.text and K.wrap(d.text, tw, "body") or {}
  local h = px(24) + K.lh.title + px(16) + #lines * (K.lh.body + px(4)) + px(20) + K.btn_h + px(24)
  d.x, d.w, d.h = K.x0 + px(32), w, h
  d.y = K.y0 + (K.y1 - K.y0 - h) // 2
  c.fill(d.x - px(6), d.y - px(6), w + px(12), h + px(12), "white")
  c.fill(d.x, d.y, w, h, "white", K.r)
  c.rect(d.x, d.y, w, h, {width = px(3), radius = K.r})
  local y = d.y + px(24)
  c.text(d.x + px(24), y, d.title, {font = "title", bold = true, w = tw, align = "center"})
  y = y + K.lh.title + px(16)
  for _, l in ipairs(lines) do
    c.text(d.x + px(24), y, l, {font = "body", w = tw, align = "center"})
    y = y + K.lh.body + px(4)
  end
  local specs = {}
  for i, b in ipairs(d.buttons) do
    -- A button closes the panel; its handler then navigates (K.go/back/open) or the page is drawn again.
    specs[i] = {text = b.text, primary = b.primary, id = "dlg", idx = i, on = function()
      modal, focus = nil, nil
      if not (b.on and b.on()) then K.render() end
    end}
  end
  K.buttons(d.x + px(24), d.y + h - px(24) - K.btn_h, tw, K.btn_h, specs)
  d.x, d.y, d.w, d.h = d.x - px(6), d.y - px(6), w + px(12), h + px(12)
end
function K.modal() return modal end

-- Toast: one line at the bottom until the next render.
function K.toast(s)
  local h = K.lh.body + px(20)
  local y = K.y1 - h - px(6)
  c.fill(K.cx, y, K.cw, h, "black", K.r)
  K.label(K.cx, y, K.cw, h, s, "body", true, "white")
  c.commit{rects = {{K.cx, y, K.cw, h}}, mode = "fast"}
end

-- ---------------------------------------------------------------- events
local function move(d)
  local n = #items
  local f = focus
  for _ = 1, n do
    f = f and ((f - 1 + d) % n + 1) or (d > 0 and 1 or n)
    if not items[f].passive then break end
  end
  if not f or items[f].passive then return end
  local old = focus and items[focus]
  focus = f
  local list = {items[focus]}
  if old and old ~= items[focus] then list[2] = old end
  K.repaint(list)
end
function K.event(e)
  local t, p = e.type, stack[#stack]
  if t == "action" then
    local it = byid[e.id .. "#" .. e.index]
    if it then
      if e.long and it.hold then it.hold(it) else it.on(it) end
    elseif e.id == "kb" then
      K.back()
    elseif e.id == "kt" and not modal then
      p.tools[e.index].on()
    elseif p.action then
      p.action(p, e)
    end
  elseif t == "key" then
    local k = e.key
    if k ~= "up" and k ~= "down" and k ~= "confirm" then return end
    if e.gesture == "double" then return end
    -- Never pass confirm to a legacy page's two-direction handler (else meant down).
    if k == "confirm" and (e.long or (e.gesture and e.gesture ~= "short")) then return end
    keymode = true
    if k ~= "confirm" and not modal and p.key and p.key(p, e) then return end
    if k == "confirm" or (k == "down" and e.long) then
      if focus and items[focus] then items[focus].on(items[focus]) else move(1) end
    elseif k == "up" and e.long then K.back()
    else move(k == "up" and -1 or 1) end
  elseif t == "swipe" then
    if modal then return end
    if p.swipe and p.swipe(p, e) then return end
    if e.dir == "right" then K.back()
    elseif p.flip and (e.dir == "up" or e.dir == "down") then p.flip(e.dir == "up" and 1 or -1) end
  elseif t == "tap" or t == "long_tap" then
    if not modal and p.tap then p.tap(p, e) end
  elseif t == "timer" then
    local f = timers[e.id]
    timers[e.id] = nil
    if f then f() end
  elseif t == "text" then
    local f = K.on_text
    K.on_text = nil
    if f then f(e.ok, e.value) end
  elseif t == "redraw" then
    K.render("half")
  end
end

-- System keyboard (Latin only on the current firmware); fn(ok, value).
function K.ask(title, initial, max, fn)
  K.on_text = fn
  bobo.input.text{title = title, initial = initial or "", max = max or 24}
end

return K
end)()

-- ==== engine.lua ====
local engine = (function()
-- calculator/engine.lua -- expression calculator, keypad model (S5 M1).
-- Single-file module: no require, no globals, no io/os/load: expressions are
-- tokenized and evaluated with the shunting-yard algorithm, never compiled.
--
-- Grammar: numbers (12, 3.5, .5), + - × ÷ (also * /), ^ (right-assoc),
-- unary minus/plus, prefix √, postfix % (x% = x / 100), parentheses.
-- Precedence: + - < × ÷ < unary - and √ < ^ < %   (so -2^2 = -4, 2^-1 = 0.5).
-- All arithmetic is in doubles (no silent int64 wrap-around); results are
-- shown with up to 12 significant digits, so 0.1 + 0.2 shows 0.3.

local M = {}

M.MAX_LEN = 80 -- bytes of input

local BIN = {
  ["+"] = {1, "L"}, ["-"] = {1, "L"}, ["*"] = {2, "L"}, ["/"] = {2, "L"}, ["^"] = {4, "R"},
}
local PREFIX_PREC = 3

local ERR = {
  empty = "请输入算式",
  syntax = "算式不完整",
  number = "数字格式不对",
  paren = "括号不匹配",
  operand = "缺少运算符",
  div0 = "不能除以 0",
  sqrt = "负数不能开方",  -- glyphs-ok: ink-calc replaces this message (E.ERR.sqrt)
  range = "超出范围",
  long = "算式太长",
}
M.ERR = ERR

-- Tokens: {k = "num", v}, {k = "bin", v}, {k = "pre", v = "neg"|"sqrt"},
-- {k = "pct"}, {k = "lp"}, {k = "rp"}.
function M.tokenize(s)
  if #s > M.MAX_LEN then return nil, ERR.long end
  s = s:gsub("×", "*"):gsub("÷", "/"):gsub("√", "r"):gsub("−", "-")  -- glyphs-ok: internal key, never drawn
  local toks, i, n = {}, 1, #s
  local expect_operand = true
  while i <= n do
    local c = s:sub(i, i)
    if c == " " then
      i = i + 1
    elseif c:match("[%d%.]") then
      local num = s:match("^[%d%.]+", i)
      local _, dots = num:gsub("%.", "")
      if dots > 1 or num == "." then return nil, ERR.number end
      if not expect_operand then return nil, ERR.operand end
      toks[#toks + 1] = {k = "num", v = tonumber(num) + 0.0}
      expect_operand = false
      i = i + #num
    elseif c == "(" then
      if not expect_operand then return nil, ERR.operand end
      toks[#toks + 1] = {k = "lp"}
      i = i + 1
    elseif c == ")" then
      if expect_operand then return nil, ERR.syntax end
      toks[#toks + 1] = {k = "rp"}
      i = i + 1
    elseif c == "%" then
      if expect_operand then return nil, ERR.syntax end
      toks[#toks + 1] = {k = "pct"}
      i = i + 1
    elseif c == "r" then
      if not expect_operand then return nil, ERR.operand end
      toks[#toks + 1] = {k = "pre", v = "sqrt"}
      i = i + 1
    elseif BIN[c] then
      if expect_operand then
        if c == "-" then
          toks[#toks + 1] = {k = "pre", v = "neg"}
        elseif c ~= "+" then
          return nil, ERR.syntax
        end
      else
        toks[#toks + 1] = {k = "bin", v = c}
        expect_operand = true
      end
      i = i + 1
    else
      return nil, ERR.syntax
    end
  end
  if #toks == 0 then return nil, ERR.empty end
  if expect_operand then return nil, ERR.syntax end
  return toks
end

-- Shunting-yard: tokens -> RPN list.
function M.to_rpn(toks)
  local out, ops = {}, {}
  for _, t in ipairs(toks) do
    if t.k == "num" or t.k == "pct" then
      out[#out + 1] = t
    elseif t.k == "pre" or t.k == "lp" then
      ops[#ops + 1] = t
    elseif t.k == "bin" then
      local p, assoc = BIN[t.v][1], BIN[t.v][2]
      while #ops > 0 do
        local top = ops[#ops]
        local tp = (top.k == "bin" and BIN[top.v][1]) or (top.k == "pre" and PREFIX_PREC) or nil
        if not tp or not (tp > p or (tp == p and assoc == "L")) then break end
        out[#out + 1] = top
        ops[#ops] = nil
      end
      ops[#ops + 1] = t
    elseif t.k == "rp" then
      while #ops > 0 and ops[#ops].k ~= "lp" do
        out[#out + 1] = ops[#ops]
        ops[#ops] = nil
      end
      if #ops == 0 then return nil, ERR.paren end
      ops[#ops] = nil
    end
  end
  while #ops > 0 do
    local top = ops[#ops]
    if top.k == "lp" then return nil, ERR.paren end
    out[#out + 1] = top
    ops[#ops] = nil
  end
  return out
end

local function finite(x) return x == x and x ~= math.huge and x ~= -math.huge end

function M.eval_rpn(rpn)
  local st = {}
  for _, t in ipairs(rpn) do
    if t.k == "num" then
      st[#st + 1] = t.v
    elseif t.k == "pct" then
      st[#st] = st[#st] / 100
    elseif t.k == "pre" then
      local a = st[#st]
      if t.v == "neg" then
        st[#st] = -a
      else
        if a < 0 then return nil, ERR.sqrt end
        st[#st] = math.sqrt(a)
      end
    else
      local b = st[#st]
      st[#st] = nil
      local a = st[#st]
      if a == nil or b == nil then return nil, ERR.syntax end
      local r
      if t.v == "+" then
        r = a + b
      elseif t.v == "-" then
        r = a - b
      elseif t.v == "*" then
        r = a * b
      elseif t.v == "/" then
        if b == 0 then return nil, ERR.div0 end
        r = a / b
      else
        if a < 0 and b ~= math.floor(b) then return nil, ERR.sqrt end
        if a == 0 and b < 0 then return nil, ERR.div0 end
        r = a ^ b
      end
      st[#st] = r
    end
    if not finite(st[#st]) then return nil, ERR.range end
  end
  if #st ~= 1 then return nil, ERR.syntax end
  return st[1]
end

-- Evaluates an expression string. Returns a number or nil, message.
function M.evaluate(s)
  local toks, err = M.tokenize(s)
  if not toks then return nil, err end
  local rpn
  rpn, err = M.to_rpn(toks)
  if not rpn then return nil, err end
  return M.eval_rpn(rpn)
end

-- Display text: integers in full up to 15 digits, otherwise 12 significant
-- digits; very large / small values in scientific form.
function M.format(x)
  if not finite(x) then return nil, ERR.range end
  if x == 0 then return "0" end
  local ax = math.abs(x)
  if ax < 1e15 and x == math.floor(x) then
    return string.format("%d", math.tointeger(x))
  end
  if ax >= 1e15 or ax < 1e-9 then
    local s = string.format("%.9e", x)
    local mant, exp = s:match("^(.-)e([%+%-]%d+)$")
    mant = mant:gsub("0+$", ""):gsub("%.$", "")
    return mant .. "e" .. tonumber(exp)
  end
  local s = string.format("%.12g", x)
  if s:find("e") then return s end
  if s:find("%.") then s = s:gsub("0+$", ""):gsub("%.$", "") end
  return s
end

-- ------------------------------------------------------------- keypad ----
-- Keys: "0".."9" "." "+" "-" "×" "÷" "^" "(" ")" "%" "√" "±" "C" "⌫" "=".

function M.new_state()
  return {expr = "", shown = nil, err = nil, done = false, history = {}}
end

local OPKEYS = {["+"] = true, ["-"] = true, ["×"] = true, ["÷"] = true, ["^"] = true, ["%"] = true}

local function drop_last_char(s)
  if s == "" then return s end
  local last = utf8.offset(s, -1)
  return s:sub(1, last - 1)
end

-- The last number in the expression: start byte, end byte (or nil).
local function last_number(s)
  local a, b = s:find("[%d%.]+$")
  return a, b
end

function M.press(st, key)
  st.err = nil
  if key == "C" then
    st.expr, st.shown, st.done = "", nil, false
    return st
  end
  if key == "⌫" then  -- glyphs-ok: internal key, never drawn
    if st.done then
      st.done = false
    else
      st.expr = drop_last_char(st.expr)
    end
    return st
  end
  if key == "=" then
    local v, err = M.evaluate(st.expr)
    if v == nil then
      st.err = err
      return st
    end
    local text = M.format(v)
    table.insert(st.history, 1, {expr = st.expr, result = text})
    if #st.history > 10 then st.history[11] = nil end
    st.expr, st.shown, st.done = text, text, true
    return st
  end
  if key == "±" then
    local a = last_number(st.expr)
    if not a then return st end
    local before = st.expr:sub(a - 1, a - 1)
    local prev = st.expr:sub(1, a - 2)
    local unary = before == "-" and (prev == "" or prev:match("[%+%-×÷%^%(]$"))
    if unary then
      st.expr = prev .. st.expr:sub(a)
    else
      st.expr = st.expr:sub(1, a - 1) .. "-" .. st.expr:sub(a)
    end
    st.done = false
    return st
  end
  if st.done then
    -- after "=": an operator continues from the result, anything else starts over
    if not OPKEYS[key] then st.expr = "" end
    st.done = false
  end
  if #st.expr + #key > M.MAX_LEN then
    st.err = ERR.long
    return st
  end
  st.expr = st.expr .. key
  return st
end

-- Running result while typing (nil when the expression is not complete).
function M.preview(st)
  local v = M.evaluate(st.expr)
  if v == nil then return nil end
  return M.format(v)
end

return M
end)()

-- ==== ui.lua ====
-- ink-calc: 计算器 (engine: apps/calculator/engine.lua — shunting-yard, no load()). Pages: calculator (live result,
-- 24-key pad) -> history (tap = take the result back, long press = delete, clear all).
local K, E = kit, engine
local c, px = K.c, K.px

local st = {calc = E.new_state(), hist = {}}
-- Two engine messages use characters the built-in font lacks.
E.ERR.operand, E.ERR.sqrt = "这里要一个运算符", "小于 0 的数不能开方"
local Calc, History = {}, {}
local display

-- {label, engine key, span}
local PAD = {
  {"C", "C"}, {"退格", "⌫"}, {"(", "("}, {")", ")"}, {"÷", "÷"},  -- glyphs-ok: second field is the engine key, the label is drawn
  {"7", "7"}, {"8", "8"}, {"9", "9"}, {"×", "×"}, {"开方", "√"},  -- glyphs-ok: second field is the engine key, the label is drawn
  {"4", "4"}, {"5", "5"}, {"6", "6"}, {"-", "-"}, {"^", "^"},
  {"1", "1"}, {"2", "2"}, {"3", "3"}, {"+", "+"}, {"%", "%"},
  {"±", "±"}, {"0", "0"}, {".", "."}, {"=", "=", 2},
}

local function save() K.save("st", st) end

local function paint_display(it)
  local s = st.calc
  -- The built-in font has no √: the expression shows 开方 in its place.
  local lines = s.expr == "" and {} or K.wrap((s.expr:gsub("√", "开方")), it.w, "title")  -- glyphs-ok: √ is replaced before drawing
  local y = it.y + px(8)
  local fit = math.max(1, (it.h - K.lh.digits_large - px(24)) // (K.lh.title + px(4)))
  for k = math.max(1, #lines - fit + 1), #lines do
    c.text(it.x, y, lines[k], {font = "title", w = it.w, align = "right"})
    y = y + K.lh.title + px(4)
  end
  local out = s.err or (s.done and "" or E.preview(s)) or ""
  if s.done then out = "= " .. s.shown end
  if s.expr == "" and out == "" then out = "0" end
  local font = (not s.err and not c.missing(out, "digits_large") and c.measure(out, "digits_large") <= it.w) and "digits_large" or "title"
  c.text(it.x, it.y + it.h - K.lh[font] - px(6), out, {font = font, bold = font == "title", w = it.w, align = "right"})
  c.line(it.x, it.y + it.h - 1, it.x + it.w, it.y + it.h - 1, {width = 1, ink = "dark"})
end

local function press(key)
  local s = st.calc
  local was = s.done
  E.press(s, key)
  if key == "=" and s.done and not was then
    table.insert(st.hist, 1, {(s.history[1].expr:gsub("√", "开方")), s.history[1].result})  -- glyphs-ok: √ is replaced before drawing
    if #st.hist > 30 then st.hist[31] = nil end
  end
  save()
  K.repaint({display})
end

Calc.title = "计算器"
Calc.tools = {{text = "历史", on = function() K.go(History) end}}
Calc.draw = function()
  local cols, rows = 5, 5
  local gap = px(8)
  local kh = math.min(px(100), (K.bottom - K.top - px(150) - gap * (rows - 1)) // rows)
  local ky = K.bottom - rows * kh - (rows - 1) * gap
  display = K.add{x = K.cx, y = K.top, w = K.cw, h = ky - K.top - px(14), paint = paint_display}
  local kw = (K.cw - gap * (cols - 1)) // cols
  local col, row = 0, 0
  for i, k in ipairs(PAD) do
    local span = k[3] or 1
    K.button{id = "key", idx = i, x = K.cx + col * (kw + gap), y = ky + row * (kh + gap), w = kw * span + gap * (span - 1),
             h = kh, text = k[1], font = #k[1] > 2 and "body" or "title", primary = k[2] == "=",
             on = function() press(k[2]) end}
    col = col + span
    if col >= cols then col, row = 0, row + 1 end
  end
end

History.title = "历史"
History.tools = {{text = "清空", on = function()
  K.dialog{title = "清空历史？", text = "共 " .. #st.hist .. " 条，清空后不能恢复。",
           buttons = {{text = "取消"}, {text = "清空", primary = true, on = function() st.hist = {}; save() end}}}
end}}
History.draw = function(p)
  local rows = {}
  for i, h in ipairs(st.hist) do
    rows[i] = {id = "hist", idx = i, text = h[1], detail = "= " .. h[2],
               on = function()
                 -- Take the result back as the start of a new expression.
                 st.calc.expr, st.calc.shown, st.calc.done, st.calc.err = h[2], nil, false, nil
                 save()
                 K.back()
               end,
               hold = function()
                 table.remove(st.hist, i)
                 save()
                 K.render()
               end}
  end
  K.list(p, rows, K.top, K.bottom - K.lh.small - px(16), "还没有算过")
  if #rows > 0 then
    c.text(K.cx, K.bottom - K.lh.small, "点一条取回结果，长按删除", {font = "small", ink = "dark", w = K.cw, align = "center"})
  end
end

return {
  start = function()
    st = K.load("st") or st
    K.open(st.page == "history" and {Calc, History} or {Calc})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == History and "history" or nil
    save()
  end,
}
