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
local dates = (function()
-- countdown/engine.lua -- 倒数日: civil date math and event rules (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. The host gives
-- the time (UTC seconds) and the time zone offset; nothing here reads a clock.
--
-- Day numbers count days since 1970-01-01 (proleptic Gregorian, any sign),
-- using Howard Hinnant's days_from_civil / civil_from_days algorithms.
--
-- Event: {id, title, date = "YYYY-MM-DD", rep = "once"|"yearly"|"monthly",
--         mode = "down" (days until) | "up" (days since / 第 N 天), pin = bool}
-- Yearly on 02-29 falls on 02-28 in common years; monthly on the 29th..31st
-- falls on the month's last day when the month is shorter.

local M = {}

local MDAYS = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}

function M.is_leap(y)
  return (y % 4 == 0 and y % 100 ~= 0) or y % 400 == 0
end

function M.days_in_month(y, m)
  if m == 2 and M.is_leap(y) then return 29 end
  return MDAYS[m]
end

function M.days_from_civil(y, m, d)
  if m <= 2 then y = y - 1 end
  local era = y // 400
  local yoe = y - era * 400
  local mp = (m + 9) % 12
  local doy = (153 * mp + 2) // 5 + d - 1
  local doe = yoe * 365 + yoe // 4 - yoe // 100 + doy
  return era * 146097 + doe - 719468
end

function M.civil_from_days(z)
  z = z + 719468
  local era = z // 146097
  local doe = z - era * 146097
  local yoe = (doe - doe // 1460 + doe // 36524 - doe // 146096) // 365
  local y = yoe + era * 400
  local doy = doe - (365 * yoe + yoe // 4 - yoe // 100)
  local mp = (5 * doy + 2) // 153
  local d = doy - (153 * mp + 2) // 5 + 1
  local m = mp < 10 and mp + 3 or mp - 9
  if m <= 2 then y = y + 1 end
  return y, m, d
end

-- 0 = Sunday ... 6 = Saturday (1970-01-01 was a Thursday).
function M.weekday(z) return (z + 4) % 7 end

-- Local day number for a UTC time; nil while the clock was never set.
function M.today(epoch, tz_offset)
  if type(epoch) ~= "number" or epoch <= 0 then return nil end
  return (epoch + (tz_offset or 0)) // 86400
end

function M.valid(y, m, d)
  return math.type(y) == "integer" and math.type(m) == "integer" and math.type(d) == "integer"
    and y >= 1 and y <= 9999 and m >= 1 and m <= 12 and d >= 1 and d <= M.days_in_month(y, m)
end

function M.parse_date(s)
  if type(s) ~= "string" then return nil end
  local y, m, d = s:match("^(%d%d%d%d)%-(%d%d)%-(%d%d)$")
  if not y then return nil end
  y, m, d = math.tointeger(tonumber(y)), math.tointeger(tonumber(m)), math.tointeger(tonumber(d))
  if not M.valid(y, m, d) then return nil end
  return y, m, d
end

function M.format_date(y, m, d) return string.format("%04d-%02d-%02d", y, m, d) end

-- Day number of month m, day d in year y, clamped to the month's last day.
local function clamped(y, m, d)
  local dim = M.days_in_month(y, m)
  return M.days_from_civil(y, m, d > dim and dim or d)
end

-- Next occurrence (>= today) of a yearly or monthly date.
function M.next_yearly(m, d, today)
  local y = M.civil_from_days(today)
  local z = clamped(y, m, d)
  if z < today then z = clamped(y + 1, m, d) end
  return z
end

function M.next_monthly(d, today)
  local y, m = M.civil_from_days(today)
  local z = clamped(y, m, d)
  if z < today then
    m = m + 1
    if m > 12 then y, m = y + 1, 1 end
    z = clamped(y, m, d)
  end
  return z
end

-- What to show for an event today:
-- {kind = "until"|"today"|"since", days = n >= 0, target = day number,
--  nth = n-th anniversary / year (yearly), count = 第 N 天 (mode "up")}
function M.status(ev, today)
  local y, m, d = M.parse_date(ev.date)
  if not y then return nil, "bad date" end
  local base = M.days_from_civil(y, m, d)
  local target = base
  local rep = ev.rep or "once"
  if rep == "yearly" and today > base then
    target = M.next_yearly(m, d, today)
  elseif rep == "monthly" and today > base then
    target = M.next_monthly(d, today)
  end
  local r = {target = target}
  if ev.mode == "up" then
    -- counting days since the start date; day 1 is the date itself
    if today < base then
      r.kind, r.days = "until", base - today
    else
      r.kind, r.days, r.count = "since", today - base, today - base + 1
    end
    return r
  end
  local diff = target - today
  if diff > 0 then
    r.kind, r.days = "until", diff
  elseif diff == 0 then
    r.kind, r.days = "today", 0
  else
    r.kind, r.days = "since", -diff
  end
  if rep == "yearly" then r.nth = (M.civil_from_days(target)) - y end
  return r
end

-- Sort for the list: pinned first; then upcoming / today by nearest date;
-- then past one-off events, most recent first.
function M.sorted(events, today)
  local rows = {}
  for _, ev in ipairs(events) do
    local st = M.status(ev, today)
    if st then rows[#rows + 1] = {ev = ev, st = st} end
  end
  local function rank(r)
    if r.st.kind == "since" and r.ev.mode ~= "up" then return 1 end
    return 0
  end
  table.sort(rows, function(a, b)
    local pa, pb = a.ev.pin and 0 or 1, b.ev.pin and 0 or 1
    if pa ~= pb then return pa < pb end
    local ra, rb = rank(a), rank(b)
    if ra ~= rb then return ra < rb end
    if ra == 0 then
      if a.st.target ~= b.st.target then return a.st.target < b.st.target end
    else
      if a.st.target ~= b.st.target then return a.st.target > b.st.target end
    end
    return tostring(a.ev.id) < tostring(b.ev.id)
  end)
  return rows
end

-- ------------------------------------------------------------- storage --
-- One app.<id> key per event ("ev.<id>"), plus "order" (comma-separated ids):
-- each value stays far below the 2048 B limit and members merge cleanly.

M.MAX_TITLE = 24 -- characters
M.MAX_EVENTS = 50

function M.check(ev)
  if type(ev.id) ~= "string" or not ev.id:match("^[a-z0-9][a-z0-9_-]*$") or #ev.id > 40 then
    return false, "bad id"
  end
  if type(ev.title) ~= "string" or ev.title == "" then return false, "empty title" end
  local len = utf8.len(ev.title)
  if not len then return false, "title is not UTF-8" end
  if len > M.MAX_TITLE then return false, "title too long" end
  if ev.title:find("[%c]") then return false, "control characters in title" end
  if not M.parse_date(ev.date) then return false, "bad date" end
  local rep = ev.rep or "once"
  if rep ~= "once" and rep ~= "yearly" and rep ~= "monthly" then return false, "bad repeat" end
  local mode = ev.mode or "down"
  if mode ~= "down" and mode ~= "up" then return false, "bad mode" end
  return true
end

function M.key(ev) return "ev." .. ev.id end

function M.encode(ev)
  local ok, err = M.check(ev)
  if not ok then return nil, err end
  return string.format("cdv1|%s|%s|%s|%d|%s", ev.date, ev.rep or "once", ev.mode or "down",
    ev.pin and 1 or 0, ev.title)
end

function M.decode(id, s)
  if type(s) ~= "string" then return nil, "bad record" end
  local date, rep, mode, pin, title = s:match("^cdv1|([%d%-]+)|(%a+)|(%a+)|([01])|(.+)$")
  if not date then return nil, "bad record" end
  local ev = {id = id, date = date, rep = rep, mode = mode, pin = pin == "1", title = title}
  local ok, err = M.check(ev)
  if not ok then return nil, err end
  return ev
end

-- Short ids from a counter: base-36 ("a", "b", ... "10", ...).
function M.new_id(n)
  local digits, s = "0123456789abcdefghijklmnopqrstuvwxyz", ""
  n = n + 10 -- start at "a"
  repeat
    local r = n % 36
    s = digits:sub(r + 1, r + 1) .. s
    n = n // 36
  until n == 0
  return s
end

return M
end)()

-- ==== habits.lua ====
local habits = (function()
-- habits.lua: one habit's check-ins as a day bitmap. h = {name=, goal= days per week (1..7), start= first day
-- number (days since 1970-01-01, local), bits= "0101..." (char k = day start + k - 1)}. A string of '0' / '1'
-- keeps a year in ~365 bytes (one store value holds about five years).
local M = {}

M.MAX_DAYS = 1800

function M.new(name, goal, today)
  return {name = name, goal = goal, start = today, bits = ""}
end

function M.is_on(h, day)
  local k = day - h.start + 1
  return k >= 1 and h.bits:sub(k, k) == "1"
end

-- Sets or clears a day; days before `start` move the start back (a late check-in).
function M.set(h, day, on)
  if day < h.start then
    if not on then return end
    h.bits = string.rep("0", h.start - day) .. h.bits
    h.start = day
  end
  local k = day - h.start + 1
  if k > #h.bits then h.bits = h.bits .. string.rep("0", k - #h.bits) end
  h.bits = h.bits:sub(1, k - 1) .. (on and "1" or "0") .. h.bits:sub(k + 1)
  if #h.bits > M.MAX_DAYS then
    local cut = #h.bits - M.MAX_DAYS
    h.bits, h.start = h.bits:sub(cut + 1), h.start + cut
  end
end

function M.toggle(h, day) M.set(h, day, not M.is_on(h, day)) end

-- Current streak: consecutive days up to today, or up to yesterday while today is still open.
function M.streak(h, today)
  local d = M.is_on(h, today) and today or today - 1
  local n = 0
  while M.is_on(h, d) do n, d = n + 1, d - 1 end
  return n
end

function M.best(h)
  local best = 0
  for run in h.bits:gmatch("1+") do best = math.max(best, #run) end
  return best
end

function M.count(h, from, to)
  local n = 0
  for d = from, to do if M.is_on(h, d) then n = n + 1 end end
  return n
end

-- Monday of the week of `day` (1970-01-01 was a Thursday).
function M.monday(day) return day - (day + 3) % 7 end

function M.week(h, today) return M.count(h, M.monday(today), today) end

function M.total(h) local _, n = h.bits:gsub("1", "") return n end

return M
end)()

-- ==== ui.lua ====
-- ink-habits: 习惯打卡. Pages: today (check boxes, streaks, week progress) -> habit detail (stats + month
-- calendar, tap a past day to fix it) -> form (name from presets or the system keyboard, weekly goal; delete).
-- Dates: local days from bobo.time.now() + tz (engine apps/countdown/engine.lua for calendar math).
local K, H, D = kit, habits, dates
local c, px = K.c, K.px

local PRESETS = {"阅读", "运动", "早睡", "记账", "学习", "写字", "听书", "早起"}
local WEEK = {"一", "二", "三", "四", "五", "六", "日"}
local st = {order = {}, next = 1}
local list = {}   -- id -> habit
local Today, Detail, Form = {}, {}, {}
local day

local function save_habit(id) K.save("h." .. id, list[id]) end
local function save() K.save("st", st) end
local function date_text(d)
  local y, m, dd = D.civil_from_days(d)
  return m .. " 月 " .. dd .. " 日  周" .. WEEK[(d + 3) % 7 + 1]
end

local function paint_box(it, f)
  local h = list[it.hid]
  local on = H.is_on(h, day)
  local b = math.min(it.w, it.h) - px(16)
  local x, y = it.x + (it.w - b) // 2, it.y + (it.h - b) // 2
  if on then
    c.fill(x, y, b, b, "black", px(8))
    c.line(x + b // 5, y + b // 2, x + b * 2 // 5, y + b * 3 // 4, {width = px(5), ink = "white"})
    c.line(x + b * 2 // 5, y + b * 3 // 4, x + b * 4 // 5, y + b // 4, {width = px(5), ink = "white"})
  else
    c.rect(x, y, b, b, {width = px(3), radius = px(8)})
  end
  if f then K.ring(it.x, it.y, it.w, it.h) end
end

local function sub_text(h)
  return "连续 " .. H.streak(h, day) .. " 天 · 本周 " .. H.week(h, day) .. " / " .. h.goal
end

-- Week card: Monday .. Sunday, how many of the habits were done each day, and this week's numbers.
local week_card
local function paint_week(it)
  local n = #st.order
  local mon = H.monday(day)
  local total, best, done = 0, 0, 0
  for _, id in ipairs(st.order) do
    local h = list[id]
    total = total + H.count(h, mon, day)
    best = math.max(best, H.streak(h, day))
    if H.is_on(h, day) then done = done + 1 end
  end
  K.card(it.x, it.y, it.w, it.h, function(bx, by, bw, bh)
    local col = bw // 7
    local bw1 = math.max(px(8), math.min(col - px(12), px(40)))
    local top = by + K.lh.small + px(6)
    local bottom = by + bh - K.lh.small - px(8)
    local hh = bottom - top
    for k = 0, 6 do
      local d = mon + k
      local x = bx + k * col + (col - bw1) // 2
      if d <= day then
        local cnt = 0
        for _, id in ipairs(st.order) do if H.is_on(list[id], d) then cnt = cnt + 1 end end
        c.rect(x, top, bw1, hh, {width = 1, radius = px(6), ink = "dark"})
        local fh = n > 0 and hh * cnt // n or 0
        if fh > 0 then c.fill(x, bottom - fh, bw1, fh, "black", px(6)) end
        c.text(bx + k * col, by, cnt .. "/" .. n, {font = "small", ink = "dark", w = col, align = "center"})
      else
        c.rect(x, top, bw1, hh, {width = 1, radius = px(6), ink = "light"})
      end
      c.text(bx + k * col, bottom + px(6), WEEK[k + 1], {font = "small", bold = d == day, w = col, align = "center",
             ink = d > day and "dark" or "black"})
      if d == day then c.fill(x, bottom + px(6) + K.lh.small, bw1, px(2), "black") end
    end
  end, {{tostring(total), "本周打卡"}, {tostring(best), "最长连续"}, {(n > 0 and done * 100 // n or 0) .. "%", "今天完成"}})
end

Today.title = "习惯打卡"
Today.tools = {{text = "+", on = function() Form.open(nil) end}}
Today.draw = function(p)
  c.text(K.cx, K.top, date_text(day), {font = "title", bold = true, w = K.cw})
  local done = 0
  for _, id in ipairs(st.order) do if H.is_on(list[id], day) then done = done + 1 end end
  c.text(K.cx, K.top, "今天 " .. done .. " / " .. #st.order, {font = "body", ink = "dark", w = K.cw, align = "right"})
  local y = K.top + K.lh.title + px(18)
  if #st.order == 0 then
    -- Empty: a sample check box, what the app does and the first step, in the middle of the page.
    local b = px(72)
    local y0 = y + (K.bottom - y - b - K.lh.title - K.lh.body - K.btn_h - px(96)) // 2
    local bx = K.cx + (K.cw - b) // 2
    c.fill(bx, y0, b, b, "black", px(12))
    c.line(bx + b // 5, y0 + b // 2, bx + b * 2 // 5, y0 + b * 3 // 4, {width = px(7), ink = "white"})
    c.line(bx + b * 2 // 5, y0 + b * 3 // 4, bx + b * 4 // 5, y0 + b // 4, {width = px(7), ink = "white"})
    y0 = y0 + b + px(28)
    c.text(K.cx, y0, "还没有习惯", {font = "title", bold = true, w = K.cw, align = "center"})
    y0 = y0 + K.lh.title + px(12)
    c.text(K.cx, y0, "每天点一下打卡，看连续天数和每周进度", {font = "body", ink = "dark", w = K.cw, align = "center"})
    K.button{id = "add", x = K.cx + K.cw // 4, y = y0 + K.lh.body + px(44), w = K.cw // 2, primary = true, font = "title",
             text = "添加第一个", on = function() Form.open(nil) end}
    return
  end
  local rh = K.row_h + px(6)
  local per = (K.bottom - y) // rh
  if #st.order > per then per = (K.bottom - y - K.btn_h - K.gap) // rh end
  p.first = math.max(1, math.min(p.first or 1, #st.order))
  -- Few habits: taller rows (bigger check boxes) and the week card in the rest of the page.
  week_card = nil
  local card_h = K.bottom - y - #st.order * rh - px(16)
  if #st.order <= per and card_h >= px(170) then
    rh = math.max(rh, math.min(px(88), (K.bottom - y - px(16) - px(240)) // #st.order))
    card_h = K.bottom - y - #st.order * rh - px(16)
    week_card = {x = K.cx, y = K.bottom - card_h, w = K.cw, h = card_h, paint = paint_week}
    paint_week(week_card)
  end
  local box = rh
  local rows = {}
  for i = p.first, math.min(#st.order, p.first + per - 1) do
    local id = st.order[i]
    local h = list[id]
    local it = K.add{id = "check", idx = i, hid = id, x = K.cx, y = y, w = box, h = rh, paint = paint_box, on = function(it)
      H.toggle(list[it.hid], day)
      save_habit(it.hid)
      rows[it.idx].sub = sub_text(list[it.hid])
      K.repaint({it, rows[it.idx], week_card})
    end}
    rows[i] = K.row{id = "habit", idx = i, x = K.cx + box + px(6), w = K.cw - box - px(6), y = y, h = rh, text = h.name,
                    sub = sub_text(h), chevron = true, bold = true, on = function() Detail.open(id) end}
    y = y + rh
  end
  if #st.order > per then
    K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
      {text = "上一页", dim = p.first == 1, on = function() if p.first > 1 then p.first = p.first - per; K.render() end end},
      {text = "下一页", dim = p.first + per > #st.order, on = function()
        if p.first + per <= #st.order then p.first = p.first + per; K.render() end end},
    })
  end
end

-- Detail: stats and a month calendar --------------------------------------------------------------------------------
local cur, month
function Detail.open(id)
  cur = id
  local y, m = D.civil_from_days(day)
  month = {y, m}
  Detail.title = list[id].name
  K.go(Detail)
end
Detail.enter = function(p) p.title = list[cur].name end
local function paint_day(it, f)
  local h = list[cur]
  local on = H.is_on(h, it.d)
  local future = it.d > day
  if on then c.fill(it.x + 2, it.y + 2, it.w - 4, it.h - 4, "black", px(8)) end
  if it.d == day then c.rect(it.x + 2, it.y + 2, it.w - 4, it.h - 4, {width = px(3), radius = px(8)}) end
  local _, _, dd = D.civil_from_days(it.d)
  c.text(it.x, it.y + (it.h - K.lh.body) // 2, tostring(dd), {font = "body", w = it.w, align = "center",
         ink = on and "white" or (future and "dark" or "black")})
  if f then K.ring(it.x, it.y, it.w, it.h, on) end
end
Detail.title = "习惯"
Detail.tools = {{text = "编辑", on = function() Form.open(cur) end}}
Detail.draw = function(p)
  local h = list[cur]
  local y = K.top
  local cw = (K.cw - 3 * K.gap) // 4
  local stats = {{"连续", H.streak(h, day)}, {"最长", H.best(h)}, {"本周", H.week(h, day) .. "/" .. h.goal}, {"总计", H.total(h)}}
  for i, s in ipairs(stats) do
    local x = K.cx + (i - 1) * (cw + K.gap)
    c.text(x, y, tostring(s[2]), {font = "digits", w = cw, align = "center"})
    c.text(x, y + K.lh.digits + px(4), s[1], {font = "small", ink = "dark", w = cw, align = "center"})
  end
  y = y + K.lh.digits + K.lh.small + px(22)
  local first = D.days_from_civil(month[1], month[2], 1)
  local n = D.days_in_month(month[1], month[2])
  local bw = px(96)
  K.button{id = "prev", x = K.cx, y = y, w = bw, text = "上月", on = function()
    month = month[2] == 1 and {month[1] - 1, 12} or {month[1], month[2] - 1}
    K.render()
  end}
  K.label(K.cx + bw, y, K.cw - 2 * bw, K.btn_h, month[1] .. "." .. month[2] .. " · " .. H.count(h, first, first + n - 1) .. " 天",
          "title", true)
  K.button{id = "next", x = K.cx + K.cw - bw, y = y, w = bw, text = "下月", on = function()
    month = month[2] == 12 and {month[1] + 1, 1} or {month[1], month[2] + 1}
    K.render()
  end}
  y = y + K.btn_h + px(14)
  local w = K.cw // 7
  for i, d in ipairs(WEEK) do c.text(K.cx + (i - 1) * w, y, d, {font = "small", ink = "dark", w = w, align = "center"}) end
  y = y + K.lh.small + px(6)
  local lead = (first + 3) % 7
  local rows = (lead + n + 6) // 7
  local ch = math.min(w, (K.bottom - K.lh.small - px(16) - y) // rows)
  for k = 0, n - 1 do
    local pos = lead + k
    K.add{id = "day", idx = k + 1, d = first + k, x = K.cx + (pos % 7) * w, y = y + (pos // 7) * ch, w = w, h = ch,
          paint = paint_day, on = function(it)
            if it.d > day then return end
            H.toggle(list[cur], it.d)
            save_habit(cur)
            K.render()
          end}
  end
  c.text(K.cx, K.bottom - K.lh.small, "点过去的日子可以补打或取消", {font = "small", ink = "dark", w = K.cw, align = "center"})
end

-- Form: new or edit ---------------------------------------------------------------------------------------------------
local draft
function Form.open(id)
  local h = id and list[id]
  draft = {id = id, name = h and h.name or PRESETS[1], goal = h and h.goal or 5}
  Form.title = id and "编辑习惯" or "新习惯"
  K.go(Form)
end
Form.draw = function()
  local y = K.top
  c.text(K.cx, y, "名称", {font = "body", ink = "dark"})
  y = y + K.lh.body + px(8)
  local cols, gap = 4, K.gap
  local w = (K.cw - gap * (cols - 1)) // cols
  for i, name in ipairs(PRESETS) do
    local r, col = (i - 1) // cols, (i - 1) % cols
    K.button{id = "preset", idx = i, x = K.cx + col * (w + gap), y = y + r * (K.btn_h + gap), w = w, text = name,
             sel = draft.name == name, on = function() draft.name = name; K.render() end}
  end
  y = y + 2 * (K.btn_h + gap)
  local custom = true
  for _, name in ipairs(PRESETS) do if name == draft.name then custom = false end end
  K.row{id = "custom", y = y, text = "自己输入", detail = custom and draft.name or "ABC / 123", chevron = true,
        on = function()
          K.ask("习惯名称", custom and draft.name or "", 24, function(ok, v)
            if ok and v ~= "" then draft.name = v end
          end)
        end}
  y = y + K.row_h + px(16)
  y = K.stepper(y, "每周目标", draft.goal .. " 天",
    function() if draft.goal > 1 then draft.goal = draft.goal - 1; K.render() end end,
    function() if draft.goal < 7 then draft.goal = draft.goal + 1; K.render() end end)
  local by = K.bottom - K.btn_h
  local specs = {{id = "save", text = "保存", primary = true, on = function()
    local id = draft.id
    if id then
      list[id].name, list[id].goal = draft.name, draft.goal
    else
      id = tostring(st.next)
      st.next = st.next + 1
      list[id] = H.new(draft.name, draft.goal, day)
      st.order[#st.order + 1] = id
      save()
    end
    save_habit(id)
    K.back()
  end}}
  if draft.id then
    table.insert(specs, 1, {id = "delete", text = "删除", on = function()
      K.dialog{title = "删除“" .. draft.name .. "”？", text = "打卡记录会一起删除。", buttons = {{text = "取消"},
        {text = "删除", primary = true, on = function()
          for i, id in ipairs(st.order) do if id == draft.id then table.remove(st.order, i) end end
          bobo.state.delete("h." .. draft.id)
          list[draft.id] = nil
          save()
          return K.open({Today}, "fast")
        end}}}
    end})
  end
  K.buttons(K.cx, by, K.cw, K.btn_h, specs)
end

local function help_page()
  return K.help("帮助", {
    "点左边的方块打卡，再点一次取消。点名称看这个习惯的月历和统计。",
    "月历里点过去的日子可以补打卡或取消；今天的格子线更粗。“本周”从周一算起，和每周目标对照。",
    "名称可以从常用里选，也可以用系统键盘输入（目前只能输入 ABC 和数字）。",
    "日期来自设备时钟。时钟没有校准时无法打卡。",
    K.KEYS,
  })
end
Today.tools[2] = {text = "?", on = function() K.go(help_page()) end}

local Clock = {title = "习惯打卡", draw = function()
  c.text(K.cx, K.top + px(60), "设备时钟还没有校准", {font = "title", bold = true, w = K.cw, align = "center"})
  c.text(K.cx, K.top + px(110), "连上网络同步时间后再来打卡。", {font = "body", w = K.cw, align = "center"})
end}

return {
  start = function()
    day = K.today()
    if not day then return K.open({Clock}) end
    st = K.load("st") or st
    for _, id in ipairs(st.order) do list[id] = K.load("h." .. id) end
    K.open({Today})
  end,
  event = function(e)
    -- A new day while the app is open: the list follows the clock.
    if e.type == "redraw" or e.type == "resume" then day = K.today() or day end
    K.event(e)
  end,
  stop = function() end,
}
