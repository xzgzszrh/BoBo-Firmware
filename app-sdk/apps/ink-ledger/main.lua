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

-- ==== ledger.lua ====
local ledger = (function()
-- ledger.lua: entries of one month and their sums. Entry = {d = local day number, a = amount in cents (> 0),
-- k = 0 spending / 1 income, c = category index, n = note}. A month is stored as text "d,a,k,c,note;..." split into
-- chunks under the store's 2048-byte value limit.
local M = {}

M.CHUNK = 1900

-- "12.5" / "12.50" / "12" -> 1250; nil when not a positive amount with at most two decimals.
function M.cents(text)
  local w, f = text:match("^(%d+)%.?(%d?%d?)$")
  if not w or #w > 9 then return nil end
  local v = tonumber(w) * 100 + (f == "" and 0 or tonumber(f) * (#f == 1 and 10 or 1))
  return v > 0 and v or nil
end

function M.money(c) return string.format("%d.%02d", c // 100, c % 100) end

function M.encode_entry(e)
  return e.d .. "," .. e.a .. "," .. e.k .. "," .. e.c .. "," .. e.n:gsub("[;,]", " ")
end

function M.chunks(list)
  local out, cur = {}, {}
  local size = 0
  for _, e in ipairs(list) do
    local s = M.encode_entry(e)
    if size + #s + 1 > M.CHUNK and #cur > 0 then
      out[#out + 1] = table.concat(cur, ";")
      cur, size = {}, 0
    end
    cur[#cur + 1] = s
    size = size + #s + 1
  end
  if #cur > 0 then out[#out + 1] = table.concat(cur, ";") end
  return out
end

function M.decode(chunks)
  local list = {}
  for _, s in ipairs(chunks) do
    for d, a, k, c, n in s:gmatch("(%-?%d+),(%d+),(%d),(%d+),([^;]*)") do
      list[#list + 1] = {d = tonumber(d), a = tonumber(a), k = tonumber(k), c = tonumber(c), n = n}
    end
  end
  return list
end

-- Newest day first; entries of one day keep their order of entry (newest first).
function M.sort(list)
  for i, e in ipairs(list) do e.i = i end
  table.sort(list, function(x, y)
    if x.d ~= y.d then return x.d > y.d end
    return x.i > y.i
  end)
  for _, e in ipairs(list) do e.i = nil end
  return list
end

-- Spending, income, spending per category (index -> cents), categories by spending (largest first).
function M.totals(list)
  local out, inc, by = 0, 0, {}
  for _, e in ipairs(list) do
    if e.k == 0 then
      out = out + e.a
      by[e.c] = (by[e.c] or 0) + e.a
    else
      inc = inc + e.a
    end
  end
  local order = {}
  for c in pairs(by) do order[#order + 1] = c end
  table.sort(order, function(x, y) return by[x] > by[y] or (by[x] == by[y] and x < y) end)
  return out, inc, by, order
end

return M
end)()

-- ==== ui.lua ====
-- ink-ledger: 记账本. Pages: month (totals, spending by category, entries; previous / next month) -> entry form
-- (spending / income, amount keypad, category, day, note; edit and delete). Months are stored as text chunks
-- "m.YYYYMM.<n>" (ledger.lua), so a month with hundreds of entries stays under the store's per-value limit.
local K, L, D = kit, ledger, dates
local c, px = K.c, K.px

local CATS = {[0] = {"买菜", "交通", "网购", "居住", "休闲", "体检", "学习", "其他"}, [1] = {"工资", "外快", "报销", "其他"}}
local WEEK = {"一", "二", "三", "四", "五", "六", "日"}
local Month, Form = {}, {}
local day, ym, entries

local function key(y, m) return string.format("m.%04d%02d.", y, m) end
local function load_month()
  local chunks = {}
  for i = 1, 64 do
    local s = bobo.state.get(key(ym[1], ym[2]) .. i)
    if not s then break end
    chunks[i] = s
  end
  entries = L.sort(L.decode(chunks))
end
local function save_month()
  local prefix = key(ym[1], ym[2])
  for _, k in ipairs(bobo.state.keys(prefix)) do bobo.state.delete(k) end
  for i, s in ipairs(L.chunks(entries)) do bobo.state.set(prefix .. i, s) end
end
local function short_date(d)
  local _, m, dd = D.civil_from_days(d)
  return m .. "." .. dd .. "  周" .. WEEK[(d + 3) % 7 + 1]
end

-- Day-by-day spending of the shown month as bars, with the biggest day, the daily average and the days with entries.
local function day_chart(x, y, w, h)
  local first = D.days_from_civil(ym[1], ym[2], 1)
  local nd = D.days_in_month(ym[1], ym[2])
  local per, mx, out, ndays = {}, 0, 0, 0
  for _, e in ipairs(entries) do
    local i = e.d - first + 1
    if i >= 1 and i <= nd and e.k == 0 then
      if not per[i] then ndays = ndays + 1 end
      per[i] = (per[i] or 0) + e.a
      mx, out = math.max(mx, per[i]), out + e.a
    end
  end
  local upto = (day >= first and day < first + nd) and day - first + 1 or nd
  K.card(x, y, w, h, function(bx, by, bw, bh)
    c.text(bx, by, "每日支出", {font = "small", ink = "dark"})
    local col = bw // nd
    local x0 = bx + (bw - col * nd) // 2
    local base = by + bh - K.lh.small - px(6)
    local top = by + K.lh.small + px(8)
    local bw1 = math.max(2, col - math.max(1, col // 5))
    c.fill(x0, base, col * nd, 1, "black")
    for i = 1, nd do
      local bx1 = x0 + (i - 1) * col + (col - bw1) // 2
      local v = per[i]
      if v and mx > 0 then
        local hh = math.max(px(3), (base - top) * v // mx)
        c.fill(bx1, base - hh, bw1, hh, "black")
      end
      if i == upto and first + i - 1 == day then c.fill(bx1, base + px(2), bw1, px(3), "black") end
    end
    for _, i in ipairs({1, 10, 20, nd}) do
      c.text(x0 + (i - 2) * col, base + px(5), tostring(i), {font = "small", ink = "dark", w = col * 3, align = "center"})
    end
  end, {{L.money(mx), "最多一天"}, {L.money(out // upto), "日均"}, {tostring(ndays), "记账天数"}})
end

Month.title = "记账本"
Month.tools = {{text = "+", on = function() Form.open(nil) end}}
Month.draw = function(p)
  local y = K.top
  local bw = px(96)
  K.button{id = "prev", x = K.cx, y = y, w = bw, text = "上月", on = function()
    ym = ym[2] == 1 and {ym[1] - 1, 12} or {ym[1], ym[2] - 1}
    load_month(); p.first = 1; K.render()
  end}
  K.label(K.cx + bw, y, K.cw - 2 * bw, K.btn_h, ym[1] .. " 年 " .. ym[2] .. " 月", "title", true)
  K.button{id = "next", x = K.cx + K.cw - bw, y = y, w = bw, text = "下月", on = function()
    ym = ym[2] == 12 and {ym[1] + 1, 1} or {ym[1], ym[2] + 1}
    load_month(); p.first = 1; K.render()
  end}
  y = y + K.btn_h + px(16)
  local out, inc, by, order = L.totals(entries)
  -- The list gets a row for every entry; height left over makes the totals bigger, shows up to five categories and
  -- a day-by-day chart of the month's spending.
  local third = K.cw // 3
  local vals = {L.money(out), L.money(inc), (inc < out and "-" or "") .. L.money(math.abs(inc - out))}
  local tf = K.num_font(K.lh.digits, third - px(10), vals)
  local ncat, cat_h = math.min(3, #order), K.lh.body + px(8)
  local spare = 0
  if #entries > 0 then
    spare = K.bottom - y - (K.lh.small + px(4) + K.lh[tf] + px(14) + ncat * cat_h + px(16)) - #entries * K.row_h
  end
  if spare > px(220) and K.num_font(K.lh.digits_large, third - px(10), vals) == "digits_large" then
    spare, tf = spare - (K.lh.digits_large - K.lh[tf]), "digits_large"
  end
  if spare > px(220) and #order > ncat then
    local more = math.min(#order, 5) - ncat
    ncat, spare = ncat + more, spare - more * cat_h
  end
  for i, label in ipairs({"支出", "收入", "结余"}) do
    c.text(K.cx + (i - 1) * third, y, label, {font = "small", ink = "dark"})
  end
  y = y + K.lh.small + px(4)
  for i, v in ipairs(vals) do c.text(K.cx + (i - 1) * third, y, v, {font = tf, w = third - px(10)}) end
  y = y + K.lh[tf] + px(14)
  -- Spending by category: the largest ones as bars.
  local lw = c.measure("其他", "body") + px(12)
  local aw = c.measure("00000.00", "body") + px(8)
  for k = 1, ncat do
    local cat = order[k]
    local w = (K.cw - lw - aw) * by[cat] // out
    c.text(K.cx, y, CATS[0][cat], {font = "body"})
    c.fill(K.cx + lw, y + px(4), math.max(w, px(4)), K.lh.body - px(8), "dark")
    c.text(K.cx + K.cw - aw, y, L.money(by[cat]), {font = "body", w = aw, align = "right"})
    y = y + K.lh.body + px(8)
  end
  if out > 0 and spare >= px(150) then
    local h = spare - px(14)
    day_chart(K.cx, y + px(4), K.cw, h)
    y = y + h + px(14)
  end
  y = y + px(6)
  c.fill(K.cx, y, K.cw, px(2), "black")
  y = y + px(8)
  local rows = {}
  for i, e in ipairs(entries) do
    rows[i] = {id = "entry", idx = i, text = CATS[e.k][e.c] .. (e.n ~= "" and ("  " .. e.n) or ""), sub = short_date(e.d),
               detail = (e.k == 0 and "-" or "+") .. L.money(e.a), bold = e.k == 1, on = function() Form.open(e) end}
  end
  if #rows == 0 then
    local by0 = y + (K.bottom - y - K.lh.title - K.lh.body - K.btn_h - px(48)) // 2
    c.text(K.cx, by0, "这个月还没有记录", {font = "title", bold = true, w = K.cw, align = "center"})
    c.text(K.cx, by0 + K.lh.title + px(12), "记下每一笔支出和收入，按月看合计和明细", {font = "body", ink = "dark", w = K.cw, align = "center"})
    K.button{id = "add", x = K.cx + K.cw // 4, y = by0 + K.lh.title + K.lh.body + px(48), w = K.cw // 2, primary = true,
             text = "记一笔", font = "title", on = function() Form.open(nil) end}
    return
  end
  K.list(p, rows, y, K.bottom)
end

-- Form ------------------------------------------------------------------------------------------------------------
local f, amount_it
function Form.open(e)
  f = {e = e, k = e and e.k or 0, c = e and e.c or 1, amount = e and L.money(e.a):gsub("%.00$", "") or "",
       d = e and e.d or day, n = e and e.n or ""}
  Form.title = e and "改一笔" or "记一笔"
  K.go(Form)
end

local function paint_amount(it)
  local s = f.amount == "" and "0" or f.amount
  c.text(it.x, it.y, (f.k == 0 and "-" or "+") .. s, {font = "digits_large", w = it.w, align = "right"})
  local note = f.n ~= "" and ("备注：" .. f.n) or ""
  c.text(it.x, it.y + K.lh.digits_large + px(2), note, {font = "small", ink = "dark", w = it.w})
end

local function type_key(k)
  local s = f.amount
  if k == "<" then s = s:sub(1, -2)
  elseif k == "." then if not s:find(".", 1, true) then s = (s == "" and "0" or s) .. "." end
  elseif not s:find("%.%d%d$") and #s < 9 then s = (s == "0" and "" or s) .. k end
  f.amount = s
  K.repaint({amount_it})
end

local function store()
  local a = L.cents(f.amount)
  if not a then return K.toast("先输入数额") end
  local y0, m0 = D.civil_from_days(f.d)
  if f.e then
    for i, x in ipairs(entries) do if x == f.e then table.remove(entries, i) end end
  end
  if y0 ~= ym[1] or m0 ~= ym[2] then
    if f.e then save_month() end
    ym = {y0, m0}
    load_month()
  end
  table.insert(entries, 1, {d = f.d, a = a, k = f.k, c = f.c, n = f.n})
  L.sort(entries)
  save_month()
  K.back()
end

Form.tools = {{text = "备注", on = function()
  K.ask("备注", f.n, 16, function(ok, v) if ok then f.n = v end end)
end}}
Form.draw = function()
  local y = K.top
  K.seg(K.cx, y, K.cw, K.btn_h, {"支出", "收入"}, f.k + 1, function(i)
    if f.k ~= i - 1 then f.k, f.c = i - 1, 1 end
    K.render()
  end, "title", "kind")
  y = y + K.btn_h + px(10)
  amount_it = K.add{x = K.cx, y = y, w = K.cw, h = K.lh.digits_large + K.lh.small + px(6), paint = paint_amount}
  y = y + amount_it.h + px(10)
  local cats, cols, gap = CATS[f.k], 4, px(8)
  local w = (K.cw - gap * (cols - 1)) // cols
  local ch = px(52)
  for i, name in ipairs(cats) do
    local r, col = (i - 1) // cols, (i - 1) % cols
    K.button{id = "cat", idx = i, x = K.cx + col * (w + gap), y = y + r * (ch + gap), w = w, h = ch, text = name,
             sel = f.c == i, on = function() f.c = i; K.render() end}
  end
  y = y + 2 * (ch + gap) + px(2)
  local rel = day - f.d
  K.seg(K.cx, y, K.cw, ch, {"今天", "1 天前", "2 天前"}, rel >= 0 and rel <= 2 and rel + 1 or 0,
        function(i) f.d = day - (i - 1); K.render() end, "body", "day")
  if rel < 0 or rel > 2 then c.text(K.cx, y - K.lh.small - px(2), short_date(f.d), {font = "small", ink = "dark"}) end
  y = y + ch + px(10)
  local by = K.bottom - K.btn_h
  local kh = math.min(px(60), (by - y - px(10) - 3 * gap) // 4)
  local kw = (K.cw - 2 * gap) // 3
  local PAD = {"7", "8", "9", "4", "5", "6", "1", "2", "3", ".", "0", "<"}
  for i, k in ipairs(PAD) do
    local r, col = (i - 1) // 3, (i - 1) % 3
    K.button{id = "key", idx = i, x = K.cx + col * (kw + gap), y = y + r * (kh + gap), w = kw, h = kh,
             text = k == "<" and "退格" or k, font = k == "<" and "body" or "title", on = function() type_key(k) end}
  end
  local specs = {{id = "save", text = "保存", primary = true, on = store}}
  if f.e then
    table.insert(specs, 1, {id = "delete", text = "删除", on = function()
      K.dialog{title = "删除这一笔？", text = CATS[f.e.k][f.e.c] .. " " .. L.money(f.e.a), buttons = {{text = "取消"},
        {text = "删除", primary = true, on = function()
          for i, x in ipairs(entries) do if x == f.e then table.remove(entries, i) end end
          save_month()
          return K.back()
        end}}}
    end})
  end
  K.buttons(K.cx, by, K.cw, K.btn_h, specs)
end

local Clock = {title = "记账本", draw = function()
  c.text(K.cx, K.top + px(60), "设备时钟还没有校准", {font = "title", bold = true, w = K.cw, align = "center"})
  c.text(K.cx, K.top + px(110), "连上网络同步时间后再来记账。", {font = "body", w = K.cw, align = "center"})
end}

return {
  start = function()
    day = K.today()
    if not day then return K.open({Clock}) end
    local y, m = D.civil_from_days(day)
    ym = {y, m}
    load_month()
    K.open({Month})
  end,
  event = K.event,
  stop = function() end,
}
