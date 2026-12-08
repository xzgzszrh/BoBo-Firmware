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

-- ==== rng.lua ====
local rng_mod = (function()
-- luakit/rng.lua -- seedable, deterministic PRNG for BoBo Lua apps (S5).
--
-- xoshiro256** seeded through splitmix64. Pure Lua 5.4/5.5: relies on 64-bit
-- integers with wrap-around arithmetic (the Lua default, and the BoBo luaconf
-- "int64 + double"). Not a cryptographic generator.
--
-- Single-file module: returns a table, creates no globals, needs no require,
-- io, os, load or math.random. Apps receive an rng object by injection, so
-- every engine is deterministic under test and never touches the global
-- math.random state.
--
--   local R = <this module>
--   local rng = R.new(seed)          -- seed: integer or string
--   rng:int(lo, hi)                  -- uniform integer in [lo, hi] (unbiased)
--   rng:int(n)                       -- uniform integer in [1, n]
--   rng:float()                      -- [0, 1)
--   rng:chance(p)                    -- true with probability p
--   rng:shuffle(t [, n])             -- Fisher-Yates, in place
--   rng:pick(t)                      -- a random element of t
--   rng:save() / R.restore(s)        -- 64-char hex state for save files

local M = {}
local Rng = {}
Rng.__index = Rng

local MAXI = math.maxinteger

local function rotl(x, k)
  return (x << k) | (x >> (64 - k))
end

-- One splitmix64 step: new state, output.
local function splitmix(s)
  s = s + 0x9E3779B97F4A7C15
  local z = s
  z = (z ~ (z >> 30)) * 0xBF58476D1CE4E5B9
  z = (z ~ (z >> 27)) * 0x94D049BB133111EB
  return s, z ~ (z >> 31)
end

local function seed_int(seed)
  local t = math.type(seed)
  if t == "integer" then return seed end
  if t == "float" then
    local i = math.tointeger(seed)
    if i then return i end
    return (string.unpack("<i8", string.pack("<d", seed)))
  end
  if type(seed) == "string" then
    local h = 0xcbf29ce484222325 -- FNV-1a 64
    for i = 1, #seed do
      h = (h ~ string.byte(seed, i)) * 0x100000001B3
    end
    return h
  end
  error("rng: seed must be an integer or a string", 3)
end

function M.new(seed)
  local s = seed_int(seed == nil and 0 or seed)
  local a, b, c, d
  s, a = splitmix(s)
  s, b = splitmix(s)
  s, c = splitmix(s)
  s, d = splitmix(s)
  if a == 0 and b == 0 and c == 0 and d == 0 then a = 1 end
  return setmetatable({a, b, c, d}, Rng)
end

-- Next raw 64-bit integer (any sign).
function Rng:next()
  local s0, s1, s2, s3 = self[1], self[2], self[3], self[4]
  local result = rotl(s1 * 5, 7) * 9
  local t = s1 << 17
  s2 = s2 ~ s0
  s3 = s3 ~ s1
  s1 = s1 ~ s2
  s0 = s0 ~ s3
  s2 = s2 ~ t
  s3 = rotl(s3, 45)
  self[1], self[2], self[3], self[4] = s0, s1, s2, s3
  return result
end

function Rng:int(lo, hi)
  if hi == nil then lo, hi = 1, lo end
  if math.type(lo) ~= "integer" or math.type(hi) ~= "integer" or lo > hi then
    error("rng:int needs integers lo <= hi", 2)
  end
  local n = hi - lo + 1
  if n <= 0 then error("rng:int range too large", 2) end
  local rem = (MAXI % n + 1) % n -- 2^63 mod n
  local limit = MAXI - rem
  while true do
    local r = self:next() >> 1 -- 0 .. 2^63-1
    if r <= limit then return lo + r % n end
  end
end

function Rng:float()
  return (self:next() >> 11) * (1.0 / 9007199254740992.0)
end

function Rng:chance(p)
  return self:float() < p
end

function Rng:shuffle(t, n)
  n = n or #t
  for i = n, 2, -1 do
    local j = self:int(1, i)
    t[i], t[j] = t[j], t[i]
  end
  return t
end

function Rng:pick(t)
  local n = #t
  if n == 0 then return nil end
  return t[self:int(1, n)]
end

function Rng:save()
  return string.format("%016x%016x%016x%016x", self[1], self[2], self[3], self[4])
end

function M.restore(s)
  if type(s) ~= "string" or #s ~= 64 or s:find("[^0-9a-fA-F]") then return nil, "bad rng state" end
  local v = {}
  for i = 1, 4 do
    v[i] = tonumber("0x" .. s:sub(i * 16 - 15, i * 16))
    if math.type(v[i]) ~= "integer" then return nil, "bad rng state" end
  end
  if v[1] == 0 and v[2] == 0 and v[3] == 0 and v[4] == 0 then return nil, "bad rng state" end
  return setmetatable(v, Rng)
end

M.Rng = Rng
return M
end)()

-- ==== engine.lua ====
local engine = (function()
-- dice-draw/engine.lua -- 掷骰 / 抛硬币 / 随机数 / 抽签 (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. Every random
-- result comes from an injected, seedable rng (rng:int, luakit/rng.lua);
-- the global math.random is never used, so results are reproducible in
-- tests and the host decides where the seed comes from.

local M = {}

M.SIDES = {2, 4, 6, 8, 10, 12, 20, 100}
M.MAX_DICE = 10
M.MAX_OPTIONS = 30
M.MAX_OPTION_LEN = 16 -- characters
M.HISTORY = 20

local VALID_SIDES = {}
for _, s in ipairs(M.SIDES) do VALID_SIDES[s] = true end

function M.roll(rng, count, sides)
  if math.type(count) ~= "integer" or count < 1 or count > M.MAX_DICE then
    return nil, "1 到 " .. M.MAX_DICE .. " 颗"  -- glyphs-ok: ink-dice never shows this (its inputs are bounded, its lists are its own)
  end
  if not VALID_SIDES[sides] then return nil, "不支持的面数" end
  local rolls, sum = {}, 0
  for i = 1, count do
    local v = rng:int(1, sides)
    rolls[i] = v
    sum = sum + v
  end
  return {rolls = rolls, sum = sum, count = count, sides = sides}
end

-- "3d6", "d20", "2d10+3", "4d6-1" -> count, sides, modifier.
function M.parse(notation)
  if type(notation) ~= "string" then return nil end
  local c, s, sign, m = notation:lower():match("^%s*(%d*)d(%d+)%s*([%+%-]?)%s*(%d*)%s*$")
  if not s then return nil end
  c = c == "" and 1 or math.tointeger(tonumber(c))
  s = math.tointeger(tonumber(s))
  local mod = 0
  if sign ~= "" then
    if m == "" then return nil end
    mod = math.tointeger(tonumber(m)) * (sign == "-" and -1 or 1)
  elseif m ~= "" then
    return nil
  end
  if c < 1 or c > M.MAX_DICE or not VALID_SIDES[s] or math.abs(mod) > 1000 then return nil end
  return c, s, mod
end

function M.roll_notation(rng, notation)
  local c, s, mod = M.parse(notation)
  if not c then return nil, "写法例如 3d6、d20、2d10+3" end
  local r = M.roll(rng, c, s)
  r.mod = mod
  r.total = r.sum + mod
  return r
end

function M.coin(rng) return rng:int(1, 2) == 1 and "heads" or "tails" end

function M.number(rng, lo, hi)
  if math.type(lo) ~= "integer" or math.type(hi) ~= "integer" then return nil, "请输入整数" end
  if lo > hi then lo, hi = hi, lo end
  if hi - lo > 1000000000 then return nil, "范围太大" end
  return rng:int(lo, hi)
end

-- k distinct options (without replacement), in draw order.
function M.draw(rng, options, k)
  k = k or 1
  local n = #options
  if n == 0 then return nil, "签筒是空的" end  -- glyphs-ok: ink-dice never shows this (its inputs are bounded, its lists are its own)
  if k < 1 or k > n then return nil, "最多抽 " .. n .. " 个" end  -- glyphs-ok: ink-dice never shows this (its inputs are bounded, its lists are its own)
  local idx = {}
  for i = 1, n do idx[i] = i end
  local picked = {}
  for t = 1, k do
    local j = rng:int(t, n)
    idx[t], idx[j] = idx[j], idx[t]
    picked[t] = options[idx[t]]
  end
  return picked
end

-- items: {{label, weight >= 0}, ...}; returns one label.
function M.weighted(rng, items)
  local total = 0
  for _, it in ipairs(items) do
    if math.type(it[2]) ~= "integer" or it[2] < 0 then return nil, "权重要是非负整数" end  -- glyphs-ok: ink-dice never shows this (its inputs are bounded, its lists are its own)
    total = total + it[2]
  end
  if total == 0 then return nil, "权重全为 0" end
  local r = rng:int(1, total)
  for _, it in ipairs(items) do
    r = r - it[2]
    if r <= 0 then return it[1] end
  end
end

-- Built-in lists to start from (users edit their own copies).
M.PRESETS = {
  {id = "food", title = "吃什么", options = {"米饭", "面条", "饺子", "火锅", "麻辣烫", "沙拉", "汉堡", "粥"}},  -- glyphs-ok: ink-dice never shows this (its inputs are bounded, its lists are its own)
  {id = "yesno", title = "做不做", options = {"做", "不做", "再想想"}},
  {id = "week", title = "哪天", options = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"}},
}

-- ------------------------------------------------------------- storage --
-- One key per list ("list.<id>"): "dlv1|title|opt1|opt2|...".

function M.check_list(list)
  if type(list.id) ~= "string" or not list.id:match("^[a-z0-9][a-z0-9_-]*$") or #list.id > 32 then
    return false, "bad id"
  end
  local function ok_text(s)
    local n = type(s) == "string" and utf8.len(s)
    return n and n >= 1 and n <= M.MAX_OPTION_LEN and not s:find("[|%c]")
  end
  if not ok_text(list.title) then return false, "bad title" end
  if #list.options < 1 or #list.options > M.MAX_OPTIONS then return false, "1 to 30 options" end
  for _, o in ipairs(list.options) do
    if not ok_text(o) then return false, "bad option" end
  end
  return true
end

function M.encode_list(list)
  local ok, err = M.check_list(list)
  if not ok then return nil, err end
  return "dlv1|" .. list.title .. "|" .. table.concat(list.options, "|")
end

function M.decode_list(id, s)
  if type(s) ~= "string" or s:sub(1, 5) ~= "dlv1|" then return nil, "bad record" end
  local parts = {}
  for p in (s:sub(6) .. "|"):gmatch("([^|]*)|") do parts[#parts + 1] = p end
  local list = {id = id, title = table.remove(parts, 1), options = parts}
  local ok, err = M.check_list(list)
  if not ok then return nil, err end
  return list
end

-- History: newest first, capped.
function M.remember(history, text)
  table.insert(history, 1, text)
  while #history > M.HISTORY do history[#history] = nil end
  return history
end

return M
end)()

-- ==== ui.lua ====
-- ink-dice: 随机工具 (engine: apps/dice-draw/engine.lua; seedable rng saved between runs).
-- One page with four tabs — dice, coin, number, draw lots — plus a history page. Only the result area and the
-- tab's own controls are refreshed after a roll.
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

local TABS = {"点数", "正反", "随机数", "选一个"}
-- Lists for "选一个" (the engine's own presets use characters the built-in font lacks).
local LISTS = {
  {title = "今天做哪个", options = {"看书", "运动", "写字", "画画", "早睡", "学习"}},
  {title = "做不做", options = {"做", "不做", "再想想"}},
  {title = "哪天", options = {"周一", "周二", "周三", "周四", "周五", "周六", "周日"}},
  {title = "1 到 10", options = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "10"}},
}
local st = {tab = 1, count = 2, sides = 6, lo = 1, hi = 100, list = 1, hist = {}, heads = 0, tails = 0}
local last  -- the latest result of the open tab: {kind=, ...}
local rng
local Main, History = {}, {}
local out

local function save()
  st.rng = rng:save()
  K.save("st", st)
end

local PIPS = {{5}, {1, 9}, {1, 5, 9}, {1, 3, 7, 9}, {1, 3, 5, 7, 9}, {1, 3, 4, 6, 7, 9}}
local function die(x, y, s, v, sides)
  c.rect(x, y, s, s, {width = px(3), radius = s // 6})
  if sides == 6 then
    local d = s // 6
    for _, p in ipairs(PIPS[v]) do
      local col, r = (p - 1) % 3, (p - 1) // 3
      c.fill(x + s // 4 + col * s // 4 - d // 2, y + s // 4 + r * s // 4 - d // 2, d, d, "black", d // 2)
    end
  else
    local font = K.num_font(s - px(8), s - px(12), {tostring(v)})
    c.text(x, y + (s - K.lh[font]) // 2, tostring(v), {font = font, w = s, align = "center"})
  end
end

local function paint_out(it)
  if not last then
    c.text(it.x, it.y + it.h // 2 - K.lh.body, "点下面的黑色按键试试", {font = "body", ink = "dark", w = it.w, align = "center"})
    return
  end
  if last.kind == "dice" then
    -- Dice as big as the area allows (width and height), the block centred with the sum under it.
    local n, gap = #last.rolls, px(14)
    local per = n <= 3 and n or (n <= 8 and 4 or 5)
    local rows = (n + per - 1) // per
    local s = math.min(px(160), (it.w - gap * (per - 1)) // per,
                       (it.h - K.lh.title - px(24) - gap * (rows - 1)) // rows)
    local y = it.y + (it.h - rows * s - (rows - 1) * gap - K.lh.title - px(16)) // 2
    for i, v in ipairs(last.rolls) do
      local r, col = (i - 1) // per, (i - 1) % per
      local inrow = math.min(per, n - r * per)
      local x = it.x + (it.w - (inrow * s + (inrow - 1) * gap)) // 2 + col * (s + gap)
      die(x, y + r * (s + gap), s, v, last.sides)
    end
    local ty = y + rows * (s + gap) - gap + px(16)
    c.text(it.x, ty, "合计 " .. last.sum, {font = "title", bold = true, w = it.w, align = "center"})
  elseif last.kind == "coin" then
    local d = math.min(it.h - K.lh.body - px(30), px(260), it.w)
    local x, y = it.x + (it.w - d) // 2, it.y + (it.h - d - K.lh.body - px(14)) // 2
    local heads = last.side == "heads"
    if heads then c.fill(x, y, d, d, "black", d // 2) else c.rect(x, y, d, d, {width = px(5), radius = d // 2}) end
    c.text(x, y + (d - K.lh.title) // 2, heads and "正面" or "反面", {font = "title", bold = true, w = d, align = "center", ink = heads and "white" or "black"})
    c.text(it.x, y + d + px(14), "正面 " .. st.heads .. " 次 · 反面 " .. st.tails .. " 次", {font = "body", ink = "dark", w = it.w, align = "center"})
  else
    -- A drawn lot: a framed card with the result and, under it, the range or the list it came from.
    local s = tostring(last.value)
    local cw, ch = math.min(it.w, px(340)), math.min(it.h - px(8), px(240))
    local x, y = it.x + (it.w - cw) // 2, it.y + (it.h - ch) // 2
    c.rect(x, y, cw, ch, {width = px(3), radius = K.r * 2})
    c.rect(x + px(8), y + px(8), cw - px(16), ch - px(16), {width = 1, radius = K.r * 2 - px(6), ink = "dark"})
    local nh = last.note and (K.lh.body + px(14)) or 0
    local font = c.missing(s, "digits_large") and "title" or K.num_font(ch - nh - px(40), cw - px(40), {s})
    c.text(x, y + (ch - nh - K.lh[font]) // 2, s, {font = font, bold = font == "title", w = cw, align = "center"})
    if last.note then c.text(x, y + ch - nh - px(10), last.note, {font = "body", ink = "dark", w = cw, align = "center"}) end
  end
end

local function record(text)
  E.remember(st.hist, text)
  save()
  K.repaint({out})
end

local function go()
  local t = st.tab
  if t == 1 then
    local r = E.roll(rng, st.count, st.sides)
    last = {kind = "dice", rolls = r.rolls, sum = r.sum, sides = st.sides}
    record(st.count .. "个" .. st.sides .. "面：" .. table.concat(r.rolls, "+") .. " = " .. r.sum)
  elseif t == 2 then
    local side = E.coin(rng)
    if side == "heads" then st.heads = st.heads + 1 else st.tails = st.tails + 1 end
    last = {kind = "coin", side = side}
    record(side == "heads" and "正反：正面" or "正反：反面")
  elseif t == 3 then
    local v = E.number(rng, st.lo, st.hi)
    last = {kind = "number", value = v, note = math.min(st.lo, st.hi) .. " 到 " .. math.max(st.lo, st.hi)}
    record("随机数 " .. last.note .. "：" .. v)
  else
    local l = LISTS[st.list]
    local v = E.draw(rng, l.options, 1)[1]
    last = {kind = "draw", value = v, note = l.title}
    record("选一个 " .. l.title .. "：" .. v)
  end
end

local function ask_number(which)
  K.ask(which == "lo" and "最小值" or "最大值", tostring(st[which]), 10, function(ok, v)
    local n = ok and math.tointeger(tonumber(v))
    if n then st[which] = n; save() end
  end)
end

Main.title = "随机工具"
Main.tools = {{text = "历史", on = function() K.go(History) end}}
Main.draw = function()
  local y = K.top
  K.seg(K.cx, y, K.cw, K.btn_h, TABS, st.tab, function(i) st.tab, last = i, nil; save(); K.render() end, nil, "tab")
  y = y + K.btn_h + px(20)
  local t = st.tab
  if t == 1 then
    y = K.stepper(y, "个数", tostring(st.count),
      function() if st.count > 1 then st.count = st.count - 1; save(); K.render() end end,
      function() if st.count < E.MAX_DICE then st.count = st.count + 1; save(); K.render() end end)
    local labels, sel = {}, 1
    for i, s in ipairs(E.SIDES) do
      if s > 2 then labels[#labels + 1] = tostring(s) end
      if s == st.sides then sel = i - 1 end
    end
    c.text(K.cx, y, "面数", {font = "body", ink = "dark"})
    y = y + K.lh.body + px(8)
    K.seg(K.cx, y, K.cw, K.btn_h, labels, sel, function(i) st.sides = E.SIDES[i + 1]; save(); K.render() end, "body", "sides")
    y = y + K.btn_h + px(16)
  elseif t == 3 then
    K.row{id = "lo", y = y, text = "最小", detail = tostring(st.lo), chevron = true, on = function() ask_number("lo") end}
    K.row{id = "hi", y = y + K.row_h, text = "最大", detail = tostring(st.hi), chevron = true, on = function() ask_number("hi") end}
    y = y + 2 * K.row_h + px(16)
  elseif t == 4 then
    local l = LISTS[st.list]
    K.row{id = "list", y = y, text = "清单：" .. l.title, sub = table.concat(l.options, " · "), chevron = true,
          on = function() st.list = st.list % #LISTS + 1; last = nil; save(); K.render() end}
    y = y + K.row_h + px(16)
  end
  local by = K.bottom - K.btn_h - px(10)
  out = K.add{x = K.cx, y = y, w = K.cw, h = by - y - px(16), paint = paint_out, on = go}
  K.button{id = "go", x = K.cx, y = by, w = K.cw, h = K.btn_h + px(10), primary = true, font = "title",
           text = ({"摇一次", "翻一次", "选一个数", "选一个"})[t], on = go}
end

History.title = "历史"
History.tools = {{text = "清空", on = function()
  K.dialog{title = "清空历史？", text = "共 " .. #st.hist .. " 条。", buttons = {{text = "取消"},
           {text = "清空", primary = true, on = function() st.hist, st.heads, st.tails = {}, 0, 0; save() end}}}
end}}
History.draw = function(p)
  local rows = {}
  for i, h in ipairs(st.hist) do rows[i] = {id = "hist", idx = i, text = h, on = function() end} end
  K.list(p, rows, K.top, K.bottom, "还没有结果")
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    K.open(st.page == "history" and {Main, History} or {Main})
  end,
  event = K.event,
  stop = function()
    st.page = K.page() == History and "history" or nil
    save()
  end,
}
