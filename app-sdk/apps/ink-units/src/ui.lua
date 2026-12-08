-- ink-units: 单位换算 (engine: apps/unit-converter/engine.lua, 9 categories incl. 市制). Pages: converter
-- (category, from, value, to, result, keypad) -> category grid / unit list / all units table / favourites + recent.
local K, E = kit, engine
local c, px = K.c, K.px

local st = {cat = "length", from = "m", to = "ft", input = "1", fav = {}, recent = {}}
local Conv, Fav = {}, {}
local shown

local function save() K.save("st", st) end
-- Names the built-in font cannot draw fall back to the symbol / id (a board without the SD system font).
local function name(s, alt) return c.missing(s) and alt or s end
local function label(cat, id)
  local u = E.unit(cat, id)
  local sym, zh = name(u.sym, u.id), name(u.zh, "")
  return (zh == "" or zh == sym) and sym or (sym .. "  " .. zh)
end
E.category("mass").zh = "重量"
local function value() return tonumber(st.input) or 0 end
local function result() return E.format(E.convert(value(), st.cat, st.from, st.to)) end
local function pair_text(p)
  local a, b = E.unit(p[1], p[2]), E.unit(p[1], p[3])
  return E.category(p[1]).zh .. "：" .. name(a.sym, a.id) .. " 到 " .. name(b.sym, b.id)
end

-- The pair in use goes to the front of "recent" (8 kept, no duplicates).
local function remember()
  local key = st.cat .. "|" .. st.from .. "|" .. st.to
  for i = #st.recent, 1, -1 do
    local p = st.recent[i]
    if p[1] .. "|" .. p[2] .. "|" .. p[3] == key then table.remove(st.recent, i) end
  end
  table.insert(st.recent, 1, {st.cat, st.from, st.to})
  if #st.recent > 8 then st.recent[9] = nil end
end

local function paint_values(it)
  local h = it.h // 2
  c.text(it.x, it.y + (h - K.lh.digits_large) // 2, st.input, {font = "digits_large", w = it.w, align = "right"})
  local r = result()
  local font = c.missing(r, "digits_large") and "title" or "digits_large"
  c.fill(it.x, it.y + h, it.w, h, "black", K.r)
  c.text(it.x, it.y + h + (h - K.lh[font]) // 2, r, {font = font, bold = true, w = it.w - px(16), align = "right", ink = "white"})
end

local function key(k)
  local s = st.input
  if k == "C" then s = "0"
  elseif k == "<" then s = #s > 1 and s:sub(1, -2) or "0"; if s == "-" then s = "0" end
  elseif k == "-" then s = s:sub(1, 1) == "-" and s:sub(2) or (s ~= "0" and "-" .. s or s)
  elseif k == "." then if not s:find(".", 1, true) then s = s .. "." end
  elseif #s < 12 then s = s == "0" and k or (s == "-0" and "-" .. k or s .. k) end
  st.input = s
  save()
  K.repaint({shown})
end

local function picker(which)
  local p = {title = which == "from" and "换算前的单位" or "换算后的单位"}
  p.draw = function()
    local rows = {}
    for i, u in ipairs(E.category(st.cat).units) do
      rows[i] = {id = "unit", idx = i, text = label(st.cat, u.id), check = st[which] == u.id,
                 on = function() st[which] = u.id; remember(); save(); K.back() end}
    end
    K.list(p, rows, K.top, K.bottom)
  end
  return p
end

-- Category tile: the name and a few of its units, as tall as the page allows (three rows of three).
local function paint_cat(it, f)
  local fill = it.on_state
  if fill then c.fill(it.x, it.y, it.w, it.h, "black", K.r) else c.rect(it.x, it.y, it.w, it.h, {width = px(2), radius = K.r}) end
  local ty = it.y + (it.h - K.lh.title - K.lh.small - px(10)) // 2
  c.text(it.x, ty, it.text, {font = "title", bold = true, w = it.w, align = "center", ink = fill and "white" or "black"})
  c.text(it.x + px(6), ty + K.lh.title + px(10), it.sample, {font = "small", w = it.w - px(12), align = "center",
         ink = fill and "white" or "dark"})
  if f then K.ring(it.x, it.y, it.w, it.h, fill) end
end
local function sample(cat, w)
  local s = ""
  for _, u in ipairs(cat.units) do
    local t = s == "" and name(u.sym, u.id) or (s .. " · " .. name(u.sym, u.id))
    if c.measure(t, "small") > w then break end
    s = t
  end
  return s
end

local function categories()
  local p = {title = "类别"}
  p.draw = function()
    local cols, gap = 3, K.gap
    local w = (K.cw - gap * (cols - 1)) // cols
    local h = math.min(px(170), (K.bottom - K.top - 2 * gap) // 3)
    for i, cat in ipairs(E.CATEGORIES) do
      local r, col = (i - 1) // cols, (i - 1) % cols
      K.button{id = "cat", idx = i, x = K.cx + col * (w + gap), y = K.top + r * (h + gap), w = w, h = h, text = cat.zh,
               sample = sample(cat, w - px(16)), paint = paint_cat,
               font = "title", sel = cat.id == st.cat, on = function()
                 st.cat, st.from, st.to = cat.id, cat.units[1].id, cat.units[2].id
                 remember()
                 save()
                 K.back()
               end}
    end
  end
  return p
end

local function table_page()
  local p = {title = "全部单位"}
  p.draw = function()
    c.text(K.cx, K.top, st.input .. " " .. label(st.cat, st.from) .. " =", {font = "body", ink = "dark", w = K.cw})
    local rows = {}
    for i, r in ipairs(E.table_for(value(), st.cat, st.from)) do
      rows[i] = {id = "row", idx = i, text = label(st.cat, r.unit.id), detail = r.text, bold = r.unit.id == st.to,
                 on = function() st.to = r.unit.id; remember(); save(); K.back() end}
    end
    K.list(p, rows, K.top + K.lh.body + px(12), K.bottom)
  end
  return p
end

local PAD = {{"7", "7"}, {"8", "8"}, {"9", "9"}, {"退格", "<"}, {"4", "4"}, {"5", "5"}, {"6", "6"}, {"C", "C"},
             {"1", "1"}, {"2", "2"}, {"3", "3"}, {"±", "-"}, {"0", "0"}, {".", "."}, {"交换", "swap"}, {"全部", "all"}}

Conv.title = "单位换算"
Conv.tools = {{text = "收藏", on = function() K.go(Fav) end}}
Conv.draw = function()
  local y = K.top
  K.row{id = "cat", y = y, text = "类别", detail = E.category(st.cat).zh, chevron = true, on = function() K.go(categories()) end}
  y = y + K.row_h
  K.row{id = "from", y = y, text = "从", detail = label(st.cat, st.from), chevron = true, on = function() K.go(picker("from")) end}
  y = y + K.row_h
  K.row{id = "to", y = y, text = "到", detail = label(st.cat, st.to), chevron = true, on = function() K.go(picker("to")) end}
  y = y + K.row_h + px(8)
  local gap, rows = px(8), 4
  local kh = math.min(px(76), (K.bottom - y - px(150) - gap * (rows - 1)) // rows)
  local ky = K.bottom - rows * kh - (rows - 1) * gap
  shown = K.add{x = K.cx, y = y, w = K.cw, h = ky - y - px(12), paint = paint_values}
  local kw = (K.cw - gap * 3) // 4
  for i, k in ipairs(PAD) do
    local r, col = (i - 1) // 4, (i - 1) % 4
    K.button{id = "key", idx = i, x = K.cx + col * (kw + gap), y = ky + r * (kh + gap), w = kw, h = kh, text = k[1],
             font = #k[1] > 2 and "body" or "title", on = function()
               if k[2] == "swap" then
                 st.from, st.to = st.to, st.from
                 st.input = result():find("e") and st.input or result()
                 remember()
                 save()
                 K.render()
               elseif k[2] == "all" then K.go(table_page())
               else key(k[2]) end
             end}
  end
end

Fav.title = "收藏与最近"
Fav.draw = function(p)
  local cur = {st.cat, st.from, st.to}
  local key_of = function(q) return q[1] .. "|" .. q[2] .. "|" .. q[3] end
  local starred
  for i, q in ipairs(st.fav) do if key_of(q) == key_of(cur) then starred = i end end
  K.button{id = "star", x = K.cx, y = K.top, w = K.cw, text = starred and "取消收藏当前换算" or "收藏当前换算：" .. pair_text(cur),
           primary = not starred, on = function()
             if starred then table.remove(st.fav, starred) else table.insert(st.fav, 1, cur) end
             save()
             K.render()
           end}
  local rows = {}
  local function use(q) return function() st.cat, st.from, st.to = q[1], q[2], q[3]; remember(); save(); K.back() end end
  for i, q in ipairs(st.fav) do
    rows[#rows + 1] = {id = "fav", idx = i, text = pair_text(q), sub = "收藏 · 长按删除", on = use(q),
                       hold = function() table.remove(st.fav, i); save(); K.render() end}
  end
  for i, q in ipairs(st.recent) do
    rows[#rows + 1] = {id = "recent", idx = i, text = pair_text(q), sub = "最近用过", on = use(q)}
  end
  K.list(p, rows, K.top + K.btn_h + px(16), K.bottom, "还没有收藏或最近的换算")
end

return {
  start = function()
    st = K.load("st") or st
    K.open({Conv})
  end,
  event = K.event,
  stop = function()
    remember()
    save()
  end,
}
