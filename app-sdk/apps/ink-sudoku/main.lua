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
-- sudoku/engine.lua -- 9x9 sudoku: solver, unique-solution check, graded
-- generator, UI helpers (S5 M1). UI-independent single-file module: no
-- require, no globals, no io/os/load; randomness from an injected rng
-- (rng:int, rng:shuffle -- luakit/rng.lua).
--
-- Grid: cells[1..81], row-major, 0 = empty. Digit d is bit (1 << (d - 1)).
--
-- Difficulty (what the player needs, not just the clue count):
--   easy   >= 36 clues, solvable with singles (naked + hidden) only
--   medium 30..35 clues, solvable with singles only
--   hard   unique, NOT solvable with singles (needs pairs / chains / guessing)
-- A puzzle solvable with singles has exactly one solution (every step is
-- forced), so easy/medium digging needs no search; hard digging checks
-- uniqueness with the bounded solver.
--
-- Work is bounded and can be spread over several host callbacks:
--   local gen = M.generator(rng, "hard")
--   repeat local done = gen:step() until done   -- one dig attempt per step
--   gen.result -> {puzzle, solution, level, clues, grade, nodes, steps}

local M = {}

local ROW, COL, BOX = {}, {}, {}
local UNITS = {} -- 27 lists of 9 cell indices
local POP, DIGIT = {}, {}

do
  for i = 1, 81 do
    local r, c = (i - 1) // 9, (i - 1) % 9
    ROW[i], COL[i], BOX[i] = r, c, (r // 3) * 3 + c // 3
  end
  for u = 0, 26 do UNITS[u + 1] = {} end
  for i = 1, 81 do
    local rr, cc, bb = UNITS[ROW[i] + 1], UNITS[9 + COL[i] + 1], UNITS[18 + BOX[i] + 1]
    rr[#rr + 1] = i
    cc[#cc + 1] = i
    bb[#bb + 1] = i
  end
  for m = 0, 511 do
    local n, x = 0, m
    while x ~= 0 do
      n = n + (x & 1)
      x = x >> 1
    end
    POP[m] = n
  end
  for d = 1, 9 do DIGIT[1 << (d - 1)] = d end
end

M.ALL = 0x1FF
M.LEVELS = {
  easy = {min_clues = 36, target = 38, singles = true},
  medium = {min_clues = 30, target = 31, singles = true},
  hard = {min_clues = 17, target = 17, singles = false},
}

local function copy(t)
  local c = {}
  for i = 1, 81 do c[i] = t[i] end
  return c
end

-- Unit masks; nil when a digit repeats in a row, column or box.
local function masks(cells)
  local rows, cols, boxes = {}, {}, {}
  for u = 0, 8 do
    rows[u], cols[u], boxes[u] = 0, 0, 0
  end
  for i = 1, 81 do
    local v = cells[i]
    if v ~= 0 then
      local bit = 1 << (v - 1)
      local r, c, b = ROW[i], COL[i], BOX[i]
      if rows[r] & bit ~= 0 or cols[c] & bit ~= 0 or boxes[b] & bit ~= 0 then return nil end
      rows[r] = rows[r] | bit
      cols[c] = cols[c] | bit
      boxes[b] = boxes[b] | bit
    end
  end
  return rows, cols, boxes
end

-- Depth-first search with the minimum-remaining-values heuristic.
-- Returns count (stops at `limit`), the first solution found, nodes used and
-- whether the node budget ran out (then count is only a lower bound).
local function search(cells_in, limit, budget, rng)
  local cells = copy(cells_in)
  local rows, cols, boxes = masks(cells)
  if not rows then return 0, nil, 0, false end
  local empties, ne = {}, 0
  for i = 1, 81 do
    if cells[i] == 0 then
      ne = ne + 1
      empties[ne] = i
    end
  end
  local count, nodes, aborted, solution = 0, 0, false, nil
  local bits_at = {} -- one reusable digit list per depth (no per-node garbage)

  local function dfs(d)
    if d > ne then
      count = count + 1
      if count == 1 then solution = copy(cells) end
      return count >= limit
    end
    nodes = nodes + 1
    if nodes > budget then
      aborted = true
      return true
    end
    local best_k, best_mask, best_n = d, 0, 10
    for k = d, ne do
      local i = empties[k]
      local m = ~(rows[ROW[i]] | cols[COL[i]] | boxes[BOX[i]]) & 0x1FF
      local n = POP[m]
      if n < best_n then
        best_k, best_mask, best_n = k, m, n
        if n <= 1 then break end
      end
    end
    if best_n == 0 then return false end
    empties[d], empties[best_k] = empties[best_k], empties[d]
    local i = empties[d]
    local r, c, b = ROW[i], COL[i], BOX[i]
    local bits, nb = bits_at[d], 0
    if not bits then
      bits = {}
      bits_at[d] = bits
    end
    local m = best_mask
    while m ~= 0 do
      local bit = m & -m
      m = m ~ bit
      nb = nb + 1
      bits[nb] = bit
    end
    if rng and nb > 1 then rng:shuffle(bits, nb) end
    for k = 1, nb do
      local bit = bits[k]
      rows[r] = rows[r] | bit
      cols[c] = cols[c] | bit
      boxes[b] = boxes[b] | bit
      cells[i] = DIGIT[bit]
      local stop = dfs(d + 1)
      rows[r] = rows[r] ~ bit
      cols[c] = cols[c] ~ bit
      boxes[b] = boxes[b] ~ bit
      cells[i] = 0
      if stop then return true end
    end
    return false
  end

  dfs(1)
  return count, solution, nodes, aborted
end

-- Number of solutions, capped at `limit` (default 2). Second result: the
-- first solution; third: nodes; fourth: true when the budget ran out.
function M.count_solutions(cells, limit, budget)
  return search(cells, limit or 2, budget or 200000, nil)
end

function M.solve(cells, budget)
  local n, sol, nodes, aborted = search(cells, 1, budget or 200000, nil)
  if n >= 1 then return sol, nodes end
  return nil, aborted and "budget" or "no solution"
end

-- Logical solver with naked and hidden singles only. Returns solved (bool),
-- the grid reached, and the counts of naked / hidden placements.
function M.solve_singles(cells_in)
  local cells = copy(cells_in)
  local rows, cols, boxes = masks(cells)
  if not rows then return false, cells, 0, 0 end
  local naked, hidden = 0, 0
  local function place(i, d)
    local bit = 1 << (d - 1)
    cells[i] = d
    rows[ROW[i]] = rows[ROW[i]] | bit
    cols[COL[i]] = cols[COL[i]] | bit
    boxes[BOX[i]] = boxes[BOX[i]] | bit
  end
  while true do
    local progress, empty = false, 0
    for i = 1, 81 do
      if cells[i] == 0 then
        local m = ~(rows[ROW[i]] | cols[COL[i]] | boxes[BOX[i]]) & 0x1FF
        local n = POP[m]
        if n == 0 then return false, cells, naked, hidden end
        if n == 1 then
          place(i, DIGIT[m])
          naked = naked + 1
          progress = true
        else
          empty = empty + 1
        end
      end
    end
    if empty == 0 and not progress then return true, cells, naked, hidden end
    if not progress then
      for u = 1, 27 do
        local unit = UNITS[u]
        for d = 1, 9 do
          local bit = 1 << (d - 1)
          local where, cnt, placed = 0, 0, false
          for k = 1, 9 do
            local i = unit[k]
            local v = cells[i]
            if v == d then
              placed = true
              break
            end
            if v == 0 and (~(rows[ROW[i]] | cols[COL[i]] | boxes[BOX[i]]) & bit) ~= 0 then
              cnt = cnt + 1
              where = i
            end
          end
          if not placed then
            if cnt == 0 then return false, cells, naked, hidden end
            if cnt == 1 then
              place(where, d)
              hidden = hidden + 1
              progress = true
            end
          end
        end
        if progress then break end
      end
      if not progress then
        local left = 0
        for i = 1, 81 do if cells[i] == 0 then left = left + 1 end end
        return left == 0, cells, naked, hidden
      end
    end
  end
end

function M.clues(cells)
  local n = 0
  for i = 1, 81 do if cells[i] ~= 0 then n = n + 1 end end
  return n
end

-- Grade of a puzzle that has a unique solution.
function M.grade(cells)
  local ok = M.solve_singles(cells)
  local clues = M.clues(cells)
  if not ok then return "hard", clues end
  if clues >= M.LEVELS.easy.min_clues then return "easy", clues end
  return "medium", clues
end

-- A random complete grid: three independent diagonal boxes, then a
-- randomized search fills the rest (always succeeds).
function M.random_solution(rng)
  local cells = {}
  for i = 1, 81 do cells[i] = 0 end
  for b = 0, 2 do
    local digits = {1, 2, 3, 4, 5, 6, 7, 8, 9}
    rng:shuffle(digits, 9)
    local k = 0
    for dr = 0, 2 do
      for dc = 0, 2 do
        k = k + 1
        cells[(b * 3 + dr) * 9 + b * 3 + dc + 1] = digits[k]
      end
    end
  end
  local n, sol, nodes = search(cells, 1, 1000000, rng)
  if n ~= 1 then error("sudoku: random fill failed") end
  return sol, nodes
end

local Gen = {}
Gen.__index = Gen

-- opts: attempts (fresh solutions tried for "hard", default 4),
--       budget (nodes per uniqueness check, default 20000)
function M.generator(rng, level, opts)
  local spec = M.LEVELS[level]
  if not spec then error("sudoku: unknown level " .. tostring(level), 2) end
  opts = opts or {}
  local self = setmetatable({
    rng = rng, level = level, spec = spec,
    attempts = opts.attempts or 4, budget = opts.budget or 20000,
    nodes = 0, steps = 0, round = 0, done = false, result = nil, best = nil,
  }, Gen)
  self:_new_round()
  return self
end

function Gen:_new_round()
  self.round = self.round + 1
  local sol, nodes = M.random_solution(self.rng)
  self.nodes = self.nodes + nodes
  self.solution = sol
  self.puzzle = copy(sol)
  -- dig order: cells paired with their 180-degree partner (symmetric puzzles)
  local order, k = {}, 0
  for i = 1, 41 do
    k = k + 1
    order[k] = i
  end
  self.rng:shuffle(order, k)
  self.order, self.pos = order, 0
  self.clues = 81
end

function Gen:_finish_round()
  local grade, clues = M.grade(self.puzzle)
  local r = {puzzle = copy(self.puzzle), solution = self.solution, level = self.level,
    clues = clues, grade = grade}
  local fits = grade == self.level
  -- Not the requested grade: keep the closest try (fewest clues) as fallback.
  if fits or not self.best or r.clues < self.best.clues then self.best = r end
  if fits or self.round >= self.attempts then
    self.best.nodes, self.best.steps, self.best.rounds = self.nodes, self.steps, self.round
    self.result, self.done = self.best, true
    return true
  end
  self:_new_round()
  return false
end

-- One dig attempt (at most one bounded uniqueness check). Returns done.
function Gen:step()
  if self.done then return true end
  self.steps = self.steps + 1
  local spec = self.spec
  if self.pos >= #self.order or self.clues <= spec.target then
    return self:_finish_round()
  end
  self.pos = self.pos + 1
  local i = self.order[self.pos]
  local j = 82 - i
  local p = self.puzzle
  local vi, vj = p[i], p[j]
  local removed = (i == j) and 1 or 2
  if self.clues - removed < spec.min_clues then return false end
  p[i], p[j] = 0, 0
  local keep
  if spec.singles then
    keep = M.solve_singles(p)
  else
    local n, _, nodes, aborted = search(p, 2, self.budget, nil)
    self.nodes = self.nodes + nodes
    keep = (n == 1 and not aborted)
  end
  if keep then
    self.clues = self.clues - removed
  else
    p[i], p[j] = vi, vj
  end
  return false
end

function M.generate(rng, level, opts)
  local g = M.generator(rng, level, opts)
  while not g:step() do end
  return g.result
end

-- ------------------------------------------------------------ UI helpers --

-- Candidate mask of an empty cell given the current entries.
function M.candidates(cells, i)
  local used = 0
  local r, c, b = ROW[i], COL[i], BOX[i]
  for j = 1, 81 do
    if j ~= i and (ROW[j] == r or COL[j] == c or BOX[j] == b) then
      local v = cells[j]
      if v ~= 0 then used = used | (1 << (v - 1)) end
    end
  end
  return ~used & 0x1FF
end

function M.digits_of(mask)
  local t = {}
  for d = 1, 9 do if mask & (1 << (d - 1)) ~= 0 then t[#t + 1] = d end end
  return t
end

-- Set of cells (index -> true) whose digit repeats in a row, column or box.
function M.conflicts(cells)
  local bad = {}
  for u = 1, 27 do
    local unit, first = UNITS[u], {}
    for k = 1, 9 do
      local i = unit[k]
      local v = cells[i]
      if v ~= 0 then
        local f = first[v]
        if f then
          bad[f] = true
          bad[i] = true
        else
          first[v] = i
        end
      end
    end
  end
  return bad
end

function M.is_solved(cells)
  for i = 1, 81 do if cells[i] == 0 then return false end end
  return next(M.conflicts(cells)) == nil
end

function M.units() return UNITS end

function M.encode(cells)
  local t = {}
  for i = 1, 81 do t[i] = cells[i] end
  return table.concat(t)
end

function M.decode(s)
  if type(s) ~= "string" then return nil end
  s = s:gsub("%.", "0")
  if #s ~= 81 or s:find("[^0-9]") then return nil end
  local cells = {}
  for i = 1, 81 do cells[i] = s:byte(i) - 48 end
  return cells
end

-- Pencil marks: 81 masks <-> 243 hex digits.
function M.encode_notes(notes)
  local t = {}
  for i = 1, 81 do t[i] = string.format("%03x", notes[i] or 0) end
  return table.concat(t)
end

function M.decode_notes(s)
  if type(s) ~= "string" or #s ~= 243 or s:find("[^0-9a-f]") then return nil end
  local n = {}
  for i = 1, 81 do
    n[i] = tonumber(s:sub(i * 3 - 2, i * 3), 16) & 0x1FF
  end
  return n
end

return M
end)()

-- ==== ui.lua ====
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
