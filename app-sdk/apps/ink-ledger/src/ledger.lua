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
