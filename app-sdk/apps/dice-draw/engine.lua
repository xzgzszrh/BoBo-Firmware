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
