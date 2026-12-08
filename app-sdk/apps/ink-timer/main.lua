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

-- ==== clock.lua ====
local clock = (function()
-- clock.lua: countdown and stopwatch state for ink-timer. Times are whole seconds from the host (`now`);
-- a running timer is kept as its end / start time, so it survives the app being closed.
local M = {}

function M.countdown(sec) return {total = sec, left = sec, ends = nil} end
function M.cd_left(t, now) return t.ends and math.max(0, t.ends - now) or t.left end
function M.cd_start(t, now) if not t.ends and t.left > 0 then t.ends = now + t.left end end
function M.cd_pause(t, now) if t.ends then t.left, t.ends = math.max(0, t.ends - now), nil end end
function M.cd_reset(t) t.left, t.ends = t.total, nil end

function M.stopwatch() return {acc = 0, since = nil, laps = {}} end
function M.sw_elapsed(s, now) return s.acc + (s.since and now - s.since or 0) end
function M.sw_start(s, now) if not s.since then s.since = now end end
function M.sw_pause(s, now) if s.since then s.acc, s.since = s.acc + now - s.since, nil end end
function M.sw_reset(s) s.acc, s.since, s.laps = 0, nil, {} end
-- A lap keeps the total and the split since the previous lap (newest first, 20 kept).
function M.sw_lap(s, now)
  local total = M.sw_elapsed(s, now)
  local prev = s.laps[1] and s.laps[1][1] or 0
  table.insert(s.laps, 1, {total, total - prev})
  if #s.laps > 20 then s.laps[21] = nil end
end

-- "25:00" style for any number of seconds (hours roll into minutes up to 999).
function M.mmss(sec) return string.format("%02d:%02d", sec // 60, sec % 60) end
function M.hms(sec)
  if sec >= 3600 then return string.format("%d:%02d:%02d", sec // 3600, sec // 60 % 60, sec % 60) end
  return M.mmss(sec)
end

-- What a countdown shows: whole minutes (rounded up) while more than a minute is left, then seconds.
-- Returns the text and the seconds until the text next changes (for an e-ink friendly refresh).
function M.cd_face(left)
  if left > 60 then
    local next_change = (left - 1) % 60 + 1
    if left - next_change <= 60 then next_change = left - 60 end
    return tostring((left + 59) // 60), "分钟", next_change
  end
  return M.mmss(left), "", 1
end

return M
end)()

-- ==== engine.lua ====
local focus = (function()
-- focus-timer/engine.lua -- 专注番茄 timer state machine (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. Nothing reads a
-- clock: every call takes `now` (UTC seconds from the host) and, where a day
-- matters, the time zone offset. A running phase is stored by its end time,
-- so it survives the app being closed while the device sleeps; whatever ends
-- while nobody looks is settled by tick() on the next start (late = true).
--
-- The app id cannot be "pomodoro" (a reserved built-in, see spec.md 4.1);
-- this engine follows the built-in's rules (focus / short / long breaks,
-- long break every N rounds, optional auto start) so both behave alike.

local M = {}

M.DEFAULTS = {focus = 25, short = 5, long = 15, every = 4, auto = false}
M.LIMITS = {focus = {1, 120}, short = {1, 30}, long = {5, 60}, every = {2, 8}}
M.LATE = 60 -- seconds: a phase that ended longer ago than this is "late"
M.KEEP_DAYS = 35

function M.settings(s)
  s = s or {}
  local out = {}
  for k, v in pairs(M.DEFAULTS) do out[k] = v end
  for k, lim in pairs(M.LIMITS) do
    local v = math.tointeger(s[k])
    if v then out[k] = math.max(lim[1], math.min(lim[2], v)) end
  end
  if s.auto ~= nil then out.auto = s.auto == true end
  return out
end

function M.new(settings)
  return {phase = "idle", timed = "focus", ends = nil, left = nil, rounds = 0,
    settings = M.settings(settings), days = {}}
end

function M.length(st, phase)
  return st.settings[phase] * 60
end

local function running(st) return st.phase == "focus" or st.phase == "short" or st.phase == "long" end
M.running = running

function M.start(st, now)
  if st.phase ~= "idle" then return false end
  st.phase = st.timed
  st.ends = now + M.length(st, st.timed)
  st.left = nil
  return true
end

function M.pause(st, now)
  if not running(st) then return false end
  st.left = math.max(0, st.ends - now)
  st.timed = st.phase
  st.phase = "paused"
  st.ends = nil
  return true
end

function M.resume(st, now)
  if st.phase ~= "paused" then return false end
  st.phase = st.timed
  st.ends = now + st.left
  st.left = nil
  return true
end

function M.stop(st)
  st.phase, st.timed, st.ends, st.left, st.rounds = "idle", "focus", nil, nil, 0
end

local function following(st, finished)
  if finished == "focus" then
    return (st.rounds % st.settings.every == 0) and "long" or "short"
  end
  return "focus"
end

-- Ends the current (or due) phase without counting it: a skipped focus is
-- followed by a short break, a skipped break by focus (a long one also
-- closes the cycle).
function M.skip(st, now)
  local cur = running(st) and st.phase or st.timed
  if st.phase == "idle" and cur == "focus" then return false end
  local nxt = "focus"
  if cur == "focus" then
    nxt = "short"
  elseif cur == "long" then
    st.rounds = 0
  end
  st.phase, st.timed, st.ends, st.left = "idle", nxt, nil, nil
  if st.settings.auto then M.start(st, now) end
  return true
end

function M.remaining(st, now)
  if running(st) then return math.max(0, st.ends - now) end
  if st.phase == "paused" then return st.left end
  return M.length(st, st.timed)
end

-- Minutes shown (rounded up: 24:01 left reads 25).
function M.minutes(st, now) return (M.remaining(st, now) + 59) // 60 end

-- Settles a phase whose time is up. Returns nil, or
-- {ended = "focus"|"short"|"long", next = phase, late = bool, day = n}.
function M.tick(st, now, tz)
  if not running(st) or now < st.ends then return nil end
  local ended, ends = st.phase, st.ends
  local late = now - ends > M.LATE
  local day = (ends + (tz or 0)) // 86400 -- the day the phase really ended
  if ended == "focus" then
    st.rounds = st.rounds + 1
    st.days[day] = (st.days[day] or 0) + 1
  end
  local nxt = following(st, ended)
  if ended == "long" then st.rounds = 0 end -- a long break closes the cycle
  st.timed, st.ends, st.left = nxt, nil, nil
  if st.settings.auto and not late then
    st.phase = nxt
    st.ends = ends + M.length(st, nxt)
  else
    st.phase = "idle"
  end
  M.prune(st, day)
  return {ended = ended, next = nxt, late = late, day = day}
end

-- When the host should wake the user (alarm / vibration), or nil.
function M.next_alarm(st)
  if running(st) then return st.ends end
  return nil
end

function M.prune(st, today)
  for d in pairs(st.days) do
    if d <= today - M.KEEP_DAYS then st.days[d] = nil end
  end
end

-- Counts of the last 7 days, oldest first (for a 7-bar chart).
function M.week(st, today)
  local t = {}
  for k = 6, 0, -1 do t[#t + 1] = st.days[today - k] or 0 end
  return t
end

function M.today_count(st, today) return st.days[today] or 0 end

-- Save: "ftv1;phase;timed;ends;left;rounds;focus,short,long,every,auto;day:n,..."
function M.encode(st)
  local s = st.settings
  local days = {}
  for d, n in pairs(st.days) do days[#days + 1] = d .. ":" .. n end
  table.sort(days)
  return string.format("ftv1;%s;%s;%d;%d;%d;%d,%d,%d,%d,%d;%s", st.phase, st.timed, st.ends or 0,
    st.left or 0, st.rounds, s.focus, s.short, s.long, s.every, s.auto and 1 or 0, table.concat(days, ","))
end

local PHASES = {idle = true, paused = true, focus = true, short = true, long = true}

function M.decode(text)
  if type(text) ~= "string" then return nil, "bad save" end
  local phase, timed, ends, left, rounds, f, sh, lo, ev, au, days =
    text:match("^ftv1;(%a+);(%a+);(%d+);(%d+);(%d+);(%d+),(%d+),(%d+),(%d+),([01]);([%d:,%-]*)$")
  if not phase or not PHASES[phase] or not PHASES[timed] or timed == "idle" or timed == "paused" then
    return nil, "bad save"
  end
  local st = M.new({focus = tonumber(f), short = tonumber(sh), long = tonumber(lo), every = tonumber(ev),
    auto = au == "1"})
  st.phase, st.timed, st.rounds = phase, timed, tonumber(rounds)
  if running(st) then st.ends = tonumber(ends) end
  if phase == "paused" then st.left = tonumber(left) end
  for d, n in days:gmatch("(%-?%d+):(%d+)") do st.days[tonumber(d)] = tonumber(n) end
  return st
end

return M
end)()

-- ==== ui.lua ====
-- ink-timer: 计时器 — countdown, stopwatch with laps, focus (pomodoro, engine apps/focus-timer/engine.lua).
-- Foreground only (alarm.at is a stub in API 7): running timers are stored by their end / start time, so closing
-- the app does not lose them, and the next start settles what ended meanwhile. E-ink: a countdown face changes once
-- a minute and only the last minute ticks every second; the stopwatch face ticks every second while it runs.
local K, C, F = kit, clock, focus
local c, px = K.c, K.px

local PRESETS = {1, 3, 5, 10, 15, 25, 30, 45, 60}
local TABS = {"倒计时", "秒表", "专注"}
local PHASE = {focus = "专注", short = "短休息", long = "长休息"}
local st = {tab = 1, cd = C.countdown(25 * 60), sw = C.stopwatch(), ft = nil, log = {}}
local Main, Settings, Records = {}, {}, {}
local face, tick_id

local function now() return bobo.time.now() or bobo.time.ms() // 1000 end
local function today() return (now() + bobo.time.tz()) // 86400 end
local function save()
  local ft = st.ft
  st.ft = nil
  st.fts = F.encode(ft)
  K.save("st", st)
  st.ft = ft
end

local function log(text)
  local t = now() + bobo.time.tz()
  table.insert(st.log, 1, {text, string.format("%d:%02d", t // 3600 % 24, t // 60 % 60)})
  if #st.log > 30 then st.log[31] = nil end
end

local function buzz(n)
  if bobo.has("haptic") then
    bobo.haptic.pulse(500)
    if n > 1 then K.after(800, function() buzz(n - 1) end) end
  end
end

local schedule
local function alert(title, text)
  buzz(3)
  save()
  K.dialog{title = title, text = text, buttons = {{text = "好", primary = true}}}
end

-- Settles whatever is due; true when something ended.
local function settle()
  local t = now()
  if st.cd.ends and C.cd_left(st.cd, t) == 0 then
    st.cd.left, st.cd.ends = 0, nil
    log("倒计时 " .. C.hms(st.cd.total) .. " 完成")
    C.cd_reset(st.cd)
    alert("时间到", "倒计时 " .. C.hms(st.cd.total) .. " 结束了。")
    return true
  end
  local r = F.tick(st.ft, t, bobo.time.tz())
  if r then
    if r.ended == "focus" then log("专注 " .. st.ft.settings.focus .. " 分钟完成") end
    alert(r.ended == "focus" and "专注结束" or "休息结束",
          (r.ended == "focus" and "休息一下吧。" or "准备开始下一轮专注。") .. (r.late and "（在应用关闭时结束）" or ""))
    return true
  end
end

schedule = function()
  K.cancel(tick_id)
  local t, wait = now(), nil
  local function sooner(s) if s and (not wait or s < wait) then wait = s end end
  if st.cd.ends then
    local left = C.cd_left(st.cd, t)
    local _, _, w = C.cd_face(left)
    sooner(st.tab == 1 and w or left)
  end
  if st.sw.since and st.tab == 2 then sooner(1) end
  if F.running(st.ft) then
    local left = F.remaining(st.ft, t)
    local _, _, w = C.cd_face(left)
    sooner(st.tab == 3 and w or left)
  end
  if wait then
    tick_id = K.after(math.max(1, wait) * 1000, function()
      tick_id = nil
      if not settle() and K.page() == Main and not K.modal() then K.repaint({face}) end
      schedule()
    end)
  end
end

local function changed()
  save()
  K.render()
  schedule()
end

-- Faces ---------------------------------------------------------------------------------------------------------
local function big(it, text, unit, sub)
  local y = it.y + px(10)
  if sub then
    c.text(it.x, y, sub, {font = "title", bold = true, w = it.w, align = "center"})
    y = y + K.lh.title + px(10)
  end
  local font = c.missing(text, "digits_large") and "title" or "digits_large"
  local tw = c.measure(text, font)
  local uw = unit ~= "" and c.measure(unit, "title") + px(8) or 0
  local x = it.x + (it.w - tw - uw) // 2
  c.text(x, y, text, {font = font})
  if uw > 0 then c.text(x + tw + px(8), y + K.lh[font] - K.lh.title, unit, {font = "title"}) end
  return y + K.lh[font] + px(12)
end
local function bar(it, y, done, total)
  local w = it.w - px(40)
  c.rect(it.x + px(20), y, w, px(14), {width = px(2), radius = px(7)})
  local f = total > 0 and w * done // total or 0
  if f > 0 then c.fill(it.x + px(20), y, f, px(14), "black", px(7)) end
end

-- Dial: 60 ticks around a circle of diameter d centred at (cx, cy); the first `on` ticks are thick (progress), every
-- fifth tick is longer. Sub-title, the time and a note sit in the middle. Its size follows the free height.
local function dial(cx, cy, d, on, sub, text, unit, note)
  local r = d // 2
  for i = 0, 59 do
    local a = i * math.pi / 30 - math.pi / 2
    local long = i % 5 == 0
    local r1 = r - (i < on and px(18) or (long and px(16) or px(8)))
    local ca, sa = math.cos(a), math.sin(a)
    c.line(cx + math.floor(ca * r1 + 0.5), cy + math.floor(sa * r1 + 0.5), cx + math.floor(ca * r + 0.5),
           cy + math.floor(sa * r + 0.5), {width = i < on and px(5) or (long and px(3) or math.max(1, px(1.5)))})
  end
  local inner = math.floor(d * 0.72)
  local font = c.missing(text, "digits_large") and "title" or "digits_large"
  local uw = unit ~= "" and c.measure(unit, "title") + px(6) or 0
  if c.measure(text, font) + uw > inner then font = "digits" end
  local tw = c.measure(text, font)
  local ty = cy - K.lh[font] // 2
  c.text(cx - inner // 2, ty - K.lh.title - px(8), sub, {font = "title", bold = true, w = inner, align = "center"})
  local x = cx - (tw + uw) // 2
  c.text(x, ty, text, {font = font})
  if uw > 0 then c.text(x + tw + px(6), ty + K.lh[font] - K.lh.title, unit, {font = "title"}) end
  if note then c.text(cx - inner // 2, ty + K.lh[font] + px(8), note, {font = "body", ink = "dark", w = inner, align = "center"}) end
end
local function dial_fits(it, d) return d >= px(190) end

local function paint_cd(it)
  local left = C.cd_left(st.cd, now())
  local text, unit = C.cd_face(left)
  if not st.cd.ends and left == st.cd.total then text, unit = C.hms(left), "" end
  local sub = st.cd.ends and "还剩" or (left < st.cd.total and "已暂停" or "倒计时")
  local d = math.min(it.w, it.h)
  if dial_fits(it, d) then
    local on = st.cd.total > 0 and (st.cd.total - left) * 60 // st.cd.total or 0
    return dial(it.x + it.w // 2, it.y + it.h // 2, d, on, sub, text, unit, left < st.cd.total and ("共 " .. C.hms(st.cd.total)) or nil)
  end
  local y = big(it, text, unit, sub)
  bar(it, y, st.cd.total - left, st.cd.total)
end
local function sw_dial(it)
  -- The dial above the laps: the laps keep up to four rows under it.
  local lap_h = K.lh.body + px(8)
  local rows = math.min(#st.sw.laps, 4)
  return math.min(it.w, it.h - rows * lap_h - (rows > 0 and px(12) or 0)), lap_h
end
local function paint_sw(it)
  local e = C.sw_elapsed(st.sw, now())
  local sub = st.sw.since and "计时中" or (e > 0 and "已暂停" or "秒表")
  local d, lap_h = sw_dial(it)
  local y
  if dial_fits(it, d) then
    local rows = math.min(#st.sw.laps, 4)
    local top = it.y + (it.h - d - rows * lap_h - (rows > 0 and px(12) or 0)) // 2
    dial(it.x + it.w // 2, top + d // 2, d, e % 60, sub, C.hms(e), "", #st.sw.laps > 0 and ("已计 " .. #st.sw.laps .. " 次") or nil)
    y = top + d + px(12)
  else
    y = big(it, C.hms(e), "", sub)
  end
  for k, lap in ipairs(st.sw.laps) do
    if y + K.lh.body > it.y + it.h then break end
    c.text(it.x + px(20), y, "第 " .. (#st.sw.laps - k + 1) .. " 次", {font = "body"})
    c.text(it.x, y, "+" .. C.hms(lap[2]) .. "   " .. C.hms(lap[1]), {font = "body", w = it.w - px(20), align = "right"})
    y = y + K.lh.body + px(8)
  end
end
local function paint_ft(it)
  local ft, t = st.ft, now()
  local left = F.remaining(ft, t)
  local text, unit = C.cd_face(left)
  local running = F.running(ft)
  local sub = running and PHASE[ft.phase] or (ft.phase == "paused" and (PHASE[ft.timed] .. " · 已暂停") or ("下一段：" .. PHASE[ft.timed]))
  local total = F.length(ft, running and ft.phase or ft.timed)
  local note = "本轮第 " .. (ft.rounds % ft.settings.every + 1) .. " 段专注 · 今天完成 " .. F.today_count(ft, today()) .. " 次"
  local d = math.min(it.w, it.h - K.lh.body - px(16))
  if dial_fits(it, d) then
    local top = it.y + (it.h - d - K.lh.body - px(16)) // 2
    dial(it.x + it.w // 2, top + d // 2, d, total > 0 and (total - left) * 60 // total or 0, sub, text, unit)
    c.text(it.x, top + d + px(16), note, {font = "body", ink = "dark", w = it.w, align = "center"})
    return
  end
  local y = big(it, text, unit, sub)
  bar(it, y, total - left, total)
  y = y + px(34)
  c.text(it.x, y, note, {font = "body", ink = "dark", w = it.w, align = "center"})
end

Main.title = "计时器"
Main.tools = {{text = "记录", on = function() K.go(Records) end}}
Main.draw = function()
  local y = K.top
  K.seg(K.cx, y, K.cw, K.btn_h, TABS, st.tab, function(i) st.tab = i; changed() end, nil, "tab")
  y = y + K.btn_h + px(16)
  local by = K.bottom - K.btn_h
  local t = st.tab
  if t == 1 then
    local cd = st.cd
    local idle = not cd.ends and cd.left == cd.total
    -- The face takes what the presets and the stepper leave (all of it while the countdown runs).
    local fh = by - px(16) - y - (idle and (3 * (K.btn_h + K.gap) + px(18) + K.btn_h + K.gap) or 0)
    face = K.add{x = K.cx, y = y, w = K.cw, h = fh, paint = paint_cd}
    y = y + fh + px(12)
    if idle then
      local cols, gap = 3, K.gap
      local w = (K.cw - gap * 2) // cols
      for i, m in ipairs(PRESETS) do
        local r, col = (i - 1) // cols, (i - 1) % cols
        K.button{id = "preset", idx = i, x = K.cx + col * (w + gap), y = y + r * (K.btn_h + gap), w = w,
                 text = m .. " 分钟", sel = cd.total == m * 60, on = function() st.cd = C.countdown(m * 60); changed() end}
      end
      y = y + 3 * (K.btn_h + gap) + px(6)
      K.stepper(y, "微调", (cd.total // 60) .. " 分",
        function() if cd.total > 60 then st.cd = C.countdown(cd.total - 60); changed() end end,
        function() if cd.total < 180 * 60 then st.cd = C.countdown(cd.total + 60); changed() end end)
    end
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {id = "start", text = cd.ends and "暂停" or (idle and "开始" or "继续"), primary = true, on = function()
        if cd.ends then C.cd_pause(cd, now()) else C.cd_start(cd, now()) end
        changed()
      end},
      {id = "reset", text = "重置", dim = idle, on = function() C.cd_reset(cd); changed() end},
    })
  elseif t == 2 then
    local sw = st.sw
    face = K.add{x = K.cx, y = y, w = K.cw, h = by - y - px(16), paint = paint_sw}
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {id = "start", text = sw.since and "暂停" or "开始", primary = true, on = function()
        if sw.since then C.sw_pause(sw, now()) else C.sw_start(sw, now()) end
        changed()
      end},
      {id = "lap", text = "计次", dim = not sw.since, on = function()
        if sw.since then C.sw_lap(sw, now()); save(); K.repaint({face}) end
      end},
      {id = "reset", text = "重置", on = function()
        if C.sw_elapsed(sw, now()) > 0 then log("秒表 " .. C.hms(C.sw_elapsed(sw, now()))) end
        C.sw_reset(sw)
        changed()
      end},
    })
  else
    local ft = st.ft
    local fh = by - px(16) - y - K.row_h - px(12)
    face = K.add{x = K.cx, y = y, w = K.cw, h = fh, paint = paint_ft}
    y = y + fh + px(12)
    K.row{id = "settings", y = y, text = "设置", detail = ft.settings.focus .. " / " .. ft.settings.short .. " / " ..
          ft.settings.long .. " 分", chevron = true, on = function() K.go(Settings) end}
    local running = F.running(ft)
    K.buttons(K.cx, by, K.cw, K.btn_h, {
      {id = "start", text = running and "暂停" or (ft.phase == "paused" and "继续" or "开始"), primary = true, on = function()
        local t2 = now()
        if running then F.pause(ft, t2) elseif ft.phase == "paused" then F.resume(ft, t2) else F.start(ft, t2) end
        changed()
      end},
      {id = "skip", text = "跳过", on = function() F.skip(ft, now()); changed() end},
      {id = "stop", text = "停止", on = function() F.stop(ft); changed() end},
    })
  end
end

Settings.title = "专注设置"
Settings.draw = function()
  local s = st.ft.settings
  local y = K.top
  local function step(label, key, unit)
    local lim = F.LIMITS[key]
    y = K.stepper(y, label, s[key] .. unit,
      function() if s[key] > lim[1] then s[key] = s[key] - 1; save(); K.render() end end,
      function() if s[key] < lim[2] then s[key] = s[key] + 1; save(); K.render() end end)
  end
  step("专注", "focus", " 分")
  step("短休息", "short", " 分")
  step("长休息", "long", " 分")
  step("长休息间隔", "every", " 轮")
  y = y + px(10)
  c.text(K.cx, y, "一段结束后", {font = "body", ink = "dark"})
  y = y + K.lh.body + px(8)
  K.seg(K.cx, y, K.cw, K.btn_h, {"等我点开始", "自动开始下一段"}, s.auto and 2 or 1,
        function(i) s.auto = i == 2; save(); K.render() end, "body", "auto")
  c.text(K.cx, y + K.btn_h + px(24), "改动从下一段开始生效。", {font = "small", ink = "dark", w = K.cw})
end

Records.title = "记录"
Records.draw = function(p)
  local week = F.week(st.ft, today())
  local y = K.top
  c.text(K.cx, y, "近 7 天专注次数", {font = "body", bold = true})
  y = y + K.lh.body + px(10)
  local h, gap = px(110), px(10)
  local w = (K.cw - gap * 6) // 7
  local top = 1
  for _, n in ipairs(week) do top = math.max(top, n) end
  for i, n in ipairs(week) do
    local x = K.cx + (i - 1) * (w + gap)
    local bh = n * (h - K.lh.small) // top
    c.fill(x, y + h - bh, w, math.max(bh, 2), i == 7 and "black" or "dark")
    c.text(x, y + h + px(4), tostring(n), {font = "small", w = w, align = "center"})
  end
  y = y + h + K.lh.small + px(20)
  local rows = {}
  for i, l in ipairs(st.log) do rows[i] = {id = "log", idx = i, text = l[1], detail = l[2], on = function() end} end
  K.list(p, rows, y, K.bottom, "完成的计时会记在这里")
end

return {
  start = function()
    st = K.load("st") or st
    st.ft = st.fts and F.decode(st.fts) or F.new()
    K.open(st.page == "records" and {Main, Records} or {Main})
    settle()
    schedule()
  end,
  event = function(e)
    K.event(e)
    if e.type == "resume" or e.type == "redraw" then settle(); schedule() end
  end,
  stop = function()
    st.page = K.page() == Records and "records" or nil
    save()
  end,
}
