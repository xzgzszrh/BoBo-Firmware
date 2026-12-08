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
-- memory-match/engine.lua -- 记忆翻牌 (pairs), turn-based for e-ink (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. The deck is
-- shuffled with an injected rng (rng:int / rng:shuffle, luakit/rng.lua).
--
-- No timed flip-back (e-ink): a mismatched pair stays face up until the next
-- tap, which first turns it down again and then handles the tap. Every call
-- returns the cards whose face changed, for partial refresh.

local M = {}

local DOWN, UP, DONE = 0, 1, 2
M.DOWN, M.UP, M.DONE = DOWN, UP, DONE

M.SIZES = {
  small = {rows = 4, cols = 4}, -- 8 pairs
  medium = {rows = 5, cols = 4}, -- 10 pairs (3.97" portrait)
  large = {rows = 6, cols = 6}, -- 18 pairs (4.7")
}

-- Shuffled deck of `pairs` symbol ids (1..pairs), each twice.
function M.new_deck(pairs, rng)
  local deck = {}
  for s = 1, pairs do
    deck[2 * s - 1] = s
    deck[2 * s] = s
  end
  rng:shuffle(deck, 2 * pairs)
  return deck
end

function M.new_game(rows, cols, rng)
  if (rows * cols) % 2 ~= 0 or rows * cols < 4 then error("memory: need an even card count >= 4", 2) end
  local n = rows * cols
  local g = {rows = rows, cols = cols, deck = M.new_deck(n // 2, rng), face = {},
    first = nil, shown = nil, moves = 0, found = 0, misses = 0, done = false}
  for i = 1, n do g.face[i] = DOWN end
  return g
end

-- Tap card i. Returns result, changed:
-- "first"    first card of a pair turned up
-- "match"    second card matches (both stay up as found)
-- "miss"     second card differs (both stay up until the next tap)
-- "won"      the last pair was found
-- "ignored"  card already up / found, or game over
function M.flip(g, i)
  local changed = {}
  if g.done or i < 1 or i > #g.deck then return "ignored", changed end
  if g.shown then -- turn the last mismatched pair down first
    for _, j in ipairs(g.shown) do
      g.face[j] = DOWN
      changed[#changed + 1] = j
    end
    g.shown = nil
  end
  if g.face[i] ~= DOWN then return "ignored", changed end
  g.face[i] = UP
  changed[#changed + 1] = i
  if not g.first then
    g.first = i
    return "first", changed
  end
  local a = g.first
  g.first = nil
  g.moves = g.moves + 1
  if g.deck[a] == g.deck[i] then
    g.face[a], g.face[i] = DONE, DONE
    g.found = g.found + 1
    if g.found * 2 == #g.deck then
      g.done = true
      return "won", changed
    end
    return "match", changed
  end
  g.misses = g.misses + 1
  g.shown = {a, i}
  return "miss", changed
end

-- Stars 1..3 from the moves used (perfect memory = pairs moves).
function M.rating(g)
  local pairs = #g.deck // 2
  if g.moves <= pairs + pairs // 2 then return 3 end
  if g.moves <= pairs * 2 then return 2 end
  return 1
end

-- Save: "mmv1;rows;cols;moves;misses;<deck as base-36 chars>;<faces 0/1/2>;first;shown"
local B36 = "0123456789abcdefghijklmnopqrstuvwxyz"
function M.encode(g)
  local d, f = {}, {}
  for i = 1, #g.deck do
    d[i] = B36:sub(g.deck[i] + 1, g.deck[i] + 1)
    f[i] = g.face[i]
  end
  local shown = g.shown and (g.shown[1] .. "," .. g.shown[2]) or ""
  return string.format("mmv1;%d;%d;%d;%d;%s;%s;%d;%s", g.rows, g.cols, g.moves, g.misses,
    table.concat(d), table.concat(f), g.first or 0, shown)
end

function M.decode(s)
  if type(s) ~= "string" then return nil, "bad save" end
  local rows, cols, moves, misses, deck, faces, first, shown =
    s:match("^mmv1;(%d+);(%d+);(%d+);(%d+);([0-9a-z]+);([012]+);(%d+);([%d,]*)$")
  if not rows then return nil, "bad save" end
  rows, cols = tonumber(rows), tonumber(cols)
  local n = rows * cols
  if n % 2 ~= 0 or #deck ~= n or #faces ~= n or n > 72 then return nil, "bad size" end
  local g = {rows = rows, cols = cols, deck = {}, face = {}, moves = tonumber(moves),
    misses = tonumber(misses), found = 0, first = nil, shown = nil, done = false}
  local count = {}
  for i = 1, n do
    local v = B36:find(deck:sub(i, i), 1, true) - 1
    g.deck[i] = v
    count[v] = (count[v] or 0) + 1
    g.face[i] = faces:byte(i) - 48
  end
  for v, c in pairs(count) do
    if c ~= 2 or v < 1 or v > n // 2 then return nil, "bad deck" end
  end
  local done = 0
  for i = 1, n do if g.face[i] == DONE then done = done + 1 end end
  g.found = done // 2
  g.done = g.found * 2 == n
  first = tonumber(first)
  if first > 0 then g.first = first end
  local a, b = shown:match("^(%d+),(%d+)$")
  if a then g.shown = {tonumber(a), tonumber(b)} end
  return g
end

return M
end)()

-- ==== ui.lua ====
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
