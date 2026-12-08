-- ink-24: 二十四点 (engine: apps/game-24/engine.lua, exact fractions). Pages: home (continue / new / card range /
-- records / help) -> game. Tap a number, an operator, another number: the result takes the first number's place.
local K, E, R = kit, engine, rng_mod
local c, px = K.c, K.px

local OPS = {"+", "-", "*", "/"}
local st = {max = 13, solved = 0, streak = 0, best_streak = 0, fast = nil, hints = 0, skipped = 0}
local g, rng, last, pick, op, note
local Game, Home = {}, {}
local cards, ops, info = {}, {}, nil

local function save()
  st.rng = rng:save()
  K.save("st", st)
  if g and not g.done then K.save("g", g) else bobo.state.delete("g") end
end

local function new_round()
  local nums = E.deal(rng, {max = st.max})
  g = E.new_round(nums)
  g.nums, g.ms, g.hinted = nums, 0, false
  pick, op, note, last = nil, nil, nil, bobo.time.ms()
  bobo.log("deal " .. table.concat(nums, ",") .. ": " .. E.solve(nums))
  save()
end

local function paint_info(it)
  c.text(it.x, it.y, "用 " .. table.concat(g.nums, "、") .. " 算出 24", {font = "title", bold = true, w = it.w, align = "center"})
  local line = note or (pick and (op and "再点另一个数" or "再点一个运算符") or "先点一个数")
  c.text(it.x, it.y + K.lh.title + px(8), line, {font = "body", ink = "dark", w = it.w, align = "center"})
end

local function paint_card(it, f)
  local item = g.items[it.i]
  if not item then
    c.rect(it.x, it.y, it.w, it.h, {width = 1, radius = K.r, ink = "dark"})
    return
  end
  local on = pick == it.i
  if on then c.fill(it.x, it.y, it.w, it.h, "black", K.r) else c.rect(it.x, it.y, it.w, it.h, {width = px(3), radius = K.r}) end
  local font = #item.label <= 3 and "digits_large" or "digits"
  if c.measure(item.label, font) > it.w - px(10) then font = "body" end
  c.text(it.x, it.y + (it.h - K.lh[font]) // 2, item.label, {font = font, w = it.w, align = "center", ink = on and "white" or "black"})
  if f then K.ring(it.x, it.y, it.w, it.h, on) end
end

local function refresh()
  local list = {info}
  for i = 1, 4 do list[#list + 1] = cards[i] end
  for i = 1, 4 do list[#list + 1] = ops[i] end
  K.repaint(list)
end

local function solved()
  g.done = true
  local now = bobo.time.ms()
  g.ms = g.ms + math.min(now - last, 120000)
  st.solved = st.solved + 1
  if g.hinted then st.streak = 0 else st.streak = st.streak + 1 end
  st.best_streak = math.max(st.best_streak, st.streak)
  local fast = not g.hinted and (not st.fast or g.ms < st.fast)
  if not g.hinted and fast then st.fast = g.ms end
  save()
  local leave = function() g = nil; return K.back() end
  K.dialog{title = "24！", cancel = leave,
           text = "用时 " .. K.clock(g.ms // 1000) .. (g.hinted and "（看过答案）" or (fast and "，最快记录！" or "")) .. "  连对 " .. st.streak .. " 题",
           buttons = {{text = "返回", on = leave}, {text = "下一题", primary = true, on = function() new_round() end}}}
end

local function tap_card(i)
  if not g.items[i] then return end
  if pick and op and i ~= pick then
    local a, b = g.items[pick].label, g.items[i].label
    local ok, err = E.combine(g, pick, op, i)
    note = ok and (a .. " " .. E.SHOW[op] .. " " .. b .. " = " .. g.items[i < pick and pick - 1 or pick].label) or err
    pick, op = nil, nil
    if ok then
      local s = E.status(g)
      if s == "won" then refresh(); return solved() end
      if s == "lost" then note = note .. "，不是 24" end
    end
    save()
    return refresh()
  end
  pick = pick ~= i and i or nil
  op = nil
  refresh()
end

local function paint_op(it, f)
  it.on_state = op == it.op
  it.dim = not pick
  K.paint_button(it, f)
end

Game.title = "二十四点"
Game.draw = function()
  info = K.add{x = K.cx, y = K.top, w = K.cw, h = K.lh.title + K.lh.body + px(12), paint = paint_info}
  local y = K.top + K.lh.title + K.lh.body + px(36)
  local gap = px(16)
  local cw = (K.cw - gap) // 2
  local ch = math.min(cw * 3 // 4, (K.bottom - y - 2 * K.btn_h - px(80)) // 2)
  for i = 1, 4 do
    local r, col = (i - 1) // 2, (i - 1) % 2
    cards[i] = K.add{id = "card", idx = i, i = i, x = K.cx + col * (cw + gap), y = y + r * (ch + gap), w = cw, h = ch,
                     paint = paint_card, on = function(it) tap_card(it.i) end}
  end
  y = y + 2 * ch + gap + px(24)
  local specs = {}
  for i, o in ipairs(OPS) do
    specs[i] = {id = "op", idx = i, op = o, text = E.SHOW[o], font = "title", paint = paint_op,
                on = function(it) if pick then op = op ~= it.op and it.op or nil; refresh() end end}
  end
  ops = K.buttons(K.cx, y, K.cw, K.btn_h, specs)
  K.buttons(K.cx, K.bottom - K.btn_h, K.cw, K.btn_h, {
    {id = "undo", text = "撤销", on = function()
      if E.undo(g) then pick, op, note = nil, nil, nil; save(); refresh() end
    end},
    {id = "reset", text = "重来", on = function()
      g.items, g.history = E.new_round(g.nums).items, {}
      pick, op, note = nil, nil, nil
      save()
      refresh()
    end},
    {id = "answer", text = "答案", on = function()
      g.hinted = true
      st.hints = st.hints + 1
      save()
      K.dialog{title = "一种算法", text = E.solve(g.nums) .. " = 24", buttons = {{text = "知道了", primary = true}}}
    end},
    {id = "skip", text = "换题", on = function()
      st.skipped, st.streak = st.skipped + 1, 0
      new_round()
      K.render()
    end},
  })
end

local function help()
  return K.help("规则", {
    "用四个数和 +、-、×、÷ 算出 24，每个数用一次。题目都有解。",
    "点一个数，再点运算符，再点另一个数：两个数合成一个新数。一直合到只剩一个数。",
    "可以出现分数，例如 8 ÷ 3 = 8/3。“撤销”退一步，“重来”回到四个数，“答案”给出一种算法（这题不计连对），“换题”跳过。",
    K.KEYS,
  })
end

local function records()
  local p = {title = "记录"}
  p.draw = function()
    K.list(p, {
      {text = "算出", detail = st.solved .. " 题", on = function() end},
      {text = "最多连对", detail = st.best_streak .. " 题", on = function() end},
      {text = "当前连对", detail = st.streak .. " 题", on = function() end},
      {text = "最快一题", detail = st.fast and K.clock(st.fast // 1000) or "-", on = function() end},
      {text = "看过答案", detail = st.hints .. " 次", on = function() end},
      {text = "换过的题", detail = st.skipped .. " 题", on = function() end},
    }, K.top, K.bottom)
  end
  return p
end

-- Home card: the four numbers in play (or a classic deal) and the records.
local function home_card(x, y, w, h)
  local nums = (g and not g.done and g.nums) or {3, 3, 8, 8}
  K.card(x, y, w, h, function(bx, by, bw, bh)
    local gap = math.max(4, px(10))
    local cw = math.min((bw - gap) // 2, ((bh - gap) // 2) * 4 // 3)
    local ch = cw * 3 // 4
    local x0, y0 = bx + (bw - 2 * cw - gap) // 2, by + (bh - 2 * ch - gap) // 2
    for i = 1, 4 do
      local cx, cy = x0 + ((i - 1) % 2) * (cw + gap), y0 + ((i - 1) // 2) * (ch + gap)
      c.rect(cx, cy, cw, ch, {width = math.max(2, px(3)), radius = math.max(4, K.r * cw // px(200))})
      local s = tostring(nums[i])
      local f = K.num_font(ch - px(8), cw - px(10), {s})
      c.text(cx, cy + (ch - K.lh[f]) // 2, s, {font = f, w = cw, align = "center"})
    end
  end, {{tostring(st.solved), "算出"}, {tostring(st.best_streak), "最多连对"},
        {st.fast and K.clock(st.fast // 1000) or "--:--", "最快一题"}})
end

Home.title = "二十四点"
Home.tools = {{text = "?", on = function() K.go(help()) end}}
Home.draw = function()
  K.menu{
    cont = g and not g.done and ("继续 · " .. table.concat(g.nums, " ")),
    on_cont = function() last = bobo.time.ms(); K.go(Game) end,
    new = "新题",
    on_new = function() new_round(); K.go(Game) end,
    card = home_card,
    settings = {{label = "数字范围", labels = {"1 到 10", "1 到 13"}, sel = st.max == 10 and 1 or 2, id = "range",
                 pick = function(i) st.max = i == 1 and 10 or 13; save(); K.render() end}},
    rows = {{id = "records", text = "记录", detail = "连对 " .. st.streak, on = function() K.go(records()) end},
            {id = "help", text = "规则与按键", on = function() K.go(help()) end}},
  }
end

return {
  start = function()
    st = K.load("st") or st
    rng = st.rng and R.restore(st.rng) or R.new(bobo.random.seed())
    g = K.load("g")
    last = bobo.time.ms()
    K.open(g and st.page == "game" and {Home, Game} or {Home})
  end,
  event = K.event,
  stop = function()
    if g then
      local now = bobo.time.ms()
      g.ms, last = g.ms + math.min(now - last, 120000), now
    end
    st.page = K.page() == Game and "game" or nil
    save()
  end,
}
