-- lua-2048: the official light-app sample (API 7). Canvas UI over the
-- 2048 engine (src/engine.lua, src/rng.lua: copied from
-- app-sdk/apps/game-2048 and app-sdk/luakit). Visuals are
-- placeholders in the system's flat style (no borders; inverse blocks);
-- the final look is still to be designed.
--
-- Input: swipe in any direction; keys ↑ / ↓ move up / down, a long press on
-- ↑ / ↓ moves left / right (only the two side keys reach apps). Toolbar icons:
-- undo one move, new game.
-- Refresh: only the changed tiles and the score are redrawn and committed as
-- fast partial refreshes; the host adds a ghost-clearing pass every so often.

local E, R = engine, rng_mod

local T = {
  zh_CN = {title = "2048", score = "分数", best = "最高", over = "没有可走的了", won = "拼出 2048 了！",
           again = "再来一局", keep = "继续", new_q = "开始新的一局？", yes = "好", no = "取消",
           hint = "滑动合并数字", save_err = "存档没写进去"},
  zh_TW = {title = "2048", score = "分數", best = "最高", over = "沒有可走的了", won = "拼出 2048 了！",
           again = "再來一局", keep = "繼續", new_q = "開始新的一局？", yes = "好", no = "取消",
           hint = "滑動合併數字", save_err = "存檔沒寫進去"},
  en = {title = "2048", score = "Score", best = "Best", over = "No moves left", won = "You made 2048!",
        again = "New game", keep = "Keep going", new_q = "Start a new game?", yes = "OK", no = "Cancel",
        hint = "Swipe to merge tiles", save_err = "Could not save"},
}
local S = T[bobo.locale()] or T.en

local c = bobo.canvas
local scr = bobo.screen()
local function px(n) return math.floor(n * scr.scale + 0.5) end

-- Layout (portrait; both boards from one formula).
local L = {}
local function layout()
  local safe = scr.safe
  L.margin = px(24)
  L.top = safe.y + scr.status_h + px(12)
  L.header_h = scr.line_h.title + px(12)
  L.gap = px(8)
  local width = safe.w - 2 * L.margin
  L.cell = (width - 5 * L.gap) // 4
  L.board = L.cell * 4 + L.gap * 5
  L.bx = safe.x + (safe.w - L.board) // 2
  L.by = L.top + L.header_h + px(24)
  L.tool_y = L.by + L.board + px(32)
  L.icon = c.icon_size("refresh") or px(32)
  L.tool_h = L.icon + px(24)
end
layout()

local rng, game, undo
local dialog -- nil, "over", "won", "new"
local save_failed = false

local function cell_rect(i)
  local r, col = (i - 1) // 4, (i - 1) % 4
  return L.bx + L.gap + col * (L.cell + L.gap), L.by + L.gap + r * (L.cell + L.gap), L.cell, L.cell
end

local function draw_tile(i)
  local x, y, w, h = cell_rect(i)
  local v = game.cells[i]
  local radius = px(10)
  c.fill(x, y, w, h, "white")
  if v == 0 then
    c.fill(x, y, w, h, "light", radius)
    return
  end
  local text = tostring(v)
  -- The system's big numeral faces; four digits take the smaller one.
  local font = #text >= 4 and "digits" or "digits_large"
  if c.missing(text, font) then font = "title" end
  if v <= 4 then
    c.rect(x, y, w, h, {width = px(2), radius = radius})
    c.text(x, y + (h - scr.line_h[font]) // 2, text, {font = font, bold = true, w = w, align = "center"})
  else
    c.fill(x, y, w, h, "black", radius)
    c.text(x, y + (h - scr.line_h[font]) // 2, text,
           {font = font, bold = true, ink = "white", w = w, align = "center"})
  end
end

local function score_rect()
  return scr.safe.x + scr.safe.w // 3, L.top, scr.safe.w - scr.safe.w // 3 - L.margin, L.header_h
end

local function draw_score()
  local x, y, w, h = score_rect()
  c.fill(x, y, w + L.margin, h, "white")
  local line = S.score .. " " .. game.score .. "   " .. S.best .. " " .. game.best
  c.text(x, y + (h - scr.line_h.body) // 2, line, {font = "body", w = w, align = "right"})
end

local function draw_toolbar()
  local cx = scr.safe.x + scr.safe.w // 2
  local slots = {{id = "undo", icon = "back", x = cx - L.tool_h - px(24)}, {id = "new", icon = "refresh", x = cx + px(24)}}
  for _, s in ipairs(slots) do
    c.fill(s.x, L.tool_y, L.tool_h, L.tool_h, "white")
    local ix = s.x + (L.tool_h - L.icon) // 2
    c.icon(s.icon, ix, L.tool_y + (L.tool_h - L.icon) // 2)
    bobo.ui.region(s.id, s.x, L.tool_y, L.tool_h, L.tool_h)
  end
end

local function draw_all(mode)
  c.clear()
  c.text(scr.safe.x + L.margin, L.top + (L.header_h - scr.line_h.title) // 2, S.title, {font = "title", bold = true})
  draw_score()
  for i = 1, 16 do draw_tile(i) end
  draw_toolbar()
  if save_failed then
    c.text(scr.safe.x, L.tool_y + L.tool_h + px(8), S.save_err, {font = "small", w = scr.safe.w, align = "center"})
  end
  if dialog then
    local title = dialog == "over" and S.over or dialog == "won" and S.won or S.new_q
    local buttons = dialog == "won" and {{id = "keep", text = S.keep}, {id = "again", text = S.again}}
                    or dialog == "new" and {{id = "no", text = S.no}, {id = "again", text = S.yes}}
                    or {{id = "again", text = S.again}}
    bobo.ui.dialog{title = title, text = S.score .. " " .. game.score, buttons = buttons}
  end
  c.commit{mode = mode or "fast"}
end

local function save()
  local ok = bobo.state.set("game", E.encode(game))
  if ok then
    bobo.state.set("best", tostring(game.best))
    bobo.state.set("rng", rng:save())
  end
  save_failed = not ok
end

local function new_game()
  local best = game and game.best or (tonumber(bobo.state.get("best")) or 0)
  game = E.start(rng, 4, best)
  undo = nil
  dialog = nil
  bobo.state.delete("undo")
  save()
  draw_all("half")
end

local function move(dir)
  if dialog then return end
  local before = E.encode(game)
  local ok, info = E.move(game, dir, rng)
  if not ok then return end
  undo = before
  bobo.state.set("undo", undo)
  save()
  -- Repaint exactly the changed tiles and the score; commit their bounds.
  local rects = {}
  for _, i in ipairs(info.changed) do
    draw_tile(i)
    local x, y, w, h = cell_rect(i)
    rects[#rects + 1] = {x, y, w, h}
  end
  draw_score()
  rects[#rects + 1] = {score_rect()}
  if info.just_won then
    dialog = "won"
    draw_all("half")
  elseif game.over then
    dialog = "over"
    draw_all("half")
  else
    c.commit{rects = rects, mode = "fast"}
  end
end

local function restore()
  local seed = bobo.state.get("rng")
  rng = seed and R.restore(seed) or R.new(bobo.random.seed())
  local saved, why = bobo.state.get("game")
  if why then save_failed = true end
  game = saved and E.decode(saved)
  undo = bobo.state.get("undo")
  if not game then
    game = E.start(rng, 4, tonumber(bobo.state.get("best")) or 0)
    save()
  end
  if game.over then dialog = "over" end
end

local SWIPE = {left = "left", right = "right", up = "up", down = "down"}

return {
  start = function()
    restore()
    draw_all("half")
  end,
  event = function(e)
    if e.type == "swipe" then
      move(SWIPE[e.dir])
    elseif e.type == "key" then
      if e.key == "up" then move(e.long and "left" or "up")
      elseif e.key == "down" then move(e.long and "right" or "down") end
    elseif e.type == "action" then
      if e.id == "new" then
        dialog = "new"
        draw_all()
      elseif e.id == "undo" and undo and not dialog then
        local g = E.decode(undo)
        if g then
          g.best = math.max(g.best, game.best)
          game, undo = g, nil
          bobo.state.delete("undo")
          save()
          draw_all()
        end
      elseif e.id == "again" then
        new_game()
      elseif e.id == "keep" or e.id == "no" then
        dialog = game.over and "over" or nil
        draw_all()
      end
    elseif e.type == "redraw" then
      draw_all("half")
    end
  end,
  stop = function()
    if game then save() end
  end,
}
