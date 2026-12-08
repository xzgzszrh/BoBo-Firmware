-- daily-poem/engine.lua -- 每日诗词 (offline) (S5 M1).
-- Single-file module: no require, no globals, no io/os/load. The poem data
-- is one string (poems.lua); only line offsets are indexed and a poem is
-- parsed when shown, so memory stays at the data size plus ~1 KB.
--
-- Daily pick: index = (day * A + salt) mod n with A coprime to n, so n
-- consecutive days show n different poems before any repeats.

local M = {}

local function fnv32(s)
  local h = 0x811c9dc5
  for i = 1, #s do h = ((h ~ s:byte(i)) * 0x01000193) & 0xffffffff end
  return h
end

local function gcd(a, b)
  while b ~= 0 do a, b = b, a % b end
  return a
end

-- book = M.new(data string)
function M.new(data)
  local offs, n, pos = {}, 0, 1
  while pos <= #data do
    local e = data:find("\n", pos, true) or (#data + 1)
    if e > pos then
      n = n + 1
      offs[n] = pos
    end
    pos = e + 1
  end
  local step = 1
  for _, a in ipairs({37, 41, 43, 47, 53, 59, 61, 67, 71, 73}) do
    if gcd(a, n) == 1 then
      step = a
      break
    end
  end
  return {data = data, offs = offs, n = n, step = step}
end

function M.count(book) return book.n end

local function raw(book, i)
  local s = book.offs[i]
  if not s then return nil end
  local e = book.data:find("\n", s, true) or (#book.data + 1)
  return book.data:sub(s, e - 1)
end

-- {title, author, dynasty, lines = {...}, id = 8 hex digits}
function M.get(book, i)
  local line = raw(book, i)
  if not line then return nil end
  local title, author, dynasty, text = line:match("^([^|]+)|([^|]+)|([^|]+)|(.+)$")
  if not title then return nil end
  local lines = {}
  for l in (text .. "/"):gmatch("([^/]+)/") do lines[#lines + 1] = l end
  return {title = title, author = author, dynasty = dynasty, lines = lines, index = i,
    id = string.format("%08x", fnv32(title .. "|" .. author))}
end

function M.daily_index(book, day, salt)
  return (day * book.step + (salt or 0)) % book.n + 1
end

function M.daily(book, day, salt) return M.get(book, M.daily_index(book, day, salt)) end

-- Indices of poems whose title, author or text contains `q` (plain text).
function M.search(book, q, limit)
  local out = {}
  if type(q) ~= "string" or q == "" then return out end
  for i = 1, book.n do
    if raw(book, i):find(q, 1, true) then
      out[#out + 1] = i
      if limit and #out >= limit then break end
    end
  end
  return out
end

function M.find_id(book, id)
  for i = 1, book.n do
    local p = M.get(book, i)
    if p.id == id then return i end
  end
  return nil
end

-- Favourites: set of poem ids <-> "id,id,..." (one app.<id> value; 72 poems
-- fit in < 700 bytes). Ids survive reordering of the data file.
function M.encode_favs(set)
  local t = {}
  for id in pairs(set) do t[#t + 1] = id end
  table.sort(t)
  return table.concat(t, ",")
end

function M.decode_favs(s)
  local set = {}
  if type(s) ~= "string" then return set end
  for id in s:gmatch("[0-9a-f]+") do
    if #id == 8 then set[id] = true end
  end
  return set
end

-- Splits a line into pieces of at most `max` characters, breaking after
-- punctuation when possible (narrow screens, large fonts).
local PUNCT = {["，"] = true, ["。"] = true, ["？"] = true, ["！"] = true, ["；"] = true, ["、"] = true, ["："] = true}

function M.wrap(line, max)
  local chars = {}
  for _, c in utf8.codes(line) do chars[#chars + 1] = utf8.char(c) end
  local out, start = {}, 1
  while start <= #chars do
    local stop = math.min(#chars, start + max - 1)
    if stop < #chars then
      local cut = nil
      for k = stop, start, -1 do
        if PUNCT[chars[k]] then
          cut = k
          break
        end
      end
      -- keep a closing punctuation mark on the line it closes
      if not cut and PUNCT[chars[stop + 1]] and stop > start then cut = stop - 1 end
      stop = cut or stop
    end
    out[#out + 1] = table.concat(chars, "", start, stop)
    start = stop + 1
  end
  return out
end

return M
