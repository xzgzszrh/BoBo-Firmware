-- Tests for daily-poem/engine.lua and poems.lua (host only).
local T = ...
local E = T.load("apps/daily-poem/engine.lua")
local DATA = T.load("apps/daily-poem/poems.lua")
local APP = "daily-poem"
local book = E.new(DATA)

T.test("static check (engine and data)", function()
  for _, f in ipairs({"engine.lua", "poems.lua"}) do
    local bad = T.static_check("apps/" .. APP .. "/" .. f)
    T.eq(#bad, 0, f .. ": " .. table.concat(bad, ", "))
  end
end)

T.test("40 to 80 well-formed poems, Tang and Song, no duplicates", function()
  local n = E.count(book)
  T.ok(n >= 40 and n <= 80, "count " .. n)
  local seen, ids, dyn = {}, {}, {}
  for i = 1, n do
    local p = assert(E.get(book, i), "record " .. i)
    T.ok(utf8.len(p.title) and utf8.len(p.author), "UTF-8 " .. i)
    T.ok(p.dynasty == "唐" or p.dynasty == "宋", p.title .. " dynasty " .. p.dynasty)
    dyn[p.dynasty] = (dyn[p.dynasty] or 0) + 1
    local key = p.title .. "|" .. p.author
    T.ok(not seen[key], "duplicate " .. key)
    seen[key] = true
    T.ok(not ids[p.id], "id clash " .. p.id)
    ids[p.id] = true
    T.ok(#p.lines >= 1)
    for _, l in ipairs(p.lines) do
      T.ok(utf8.len(l), "UTF-8 line in " .. p.title)
      T.ok(not l:find("[%w%s]"), "no ASCII letters / spaces in " .. p.title .. ": " .. l)
      local last = utf8.char(utf8.codepoint(l, utf8.offset(l, -1)))
      T.ok(last == "。" or last == "？" or last == "！" or last == "，", p.title .. " line ends with punctuation")
    end
  end
  T.ok(dyn["唐"] >= 20 and dyn["宋"] >= 15)
  T.metric(APP, "poems", n, string.format("(唐 %d / 宋 %d)", dyn["唐"], dyn["宋"]))
end)

T.test("every character is a URO ideograph or known punctuation (system font 标准版 covers them)", function()
  local PUNCT = {["，"] = true, ["。"] = true, ["？"] = true, ["！"] = true, ["、"] = true,
    ["；"] = true, ["："] = true, ["·"] = true, ["（"] = true, ["）"] = true}
  local distinct, n = {}, 0
  for i = 1, E.count(book) do
    local p = E.get(book, i)
    for _, s in ipairs({p.title, p.author, p.dynasty, table.concat(p.lines)}) do
      for _, c in utf8.codes(s) do
        local ch = utf8.char(c)
        T.ok((c >= 0x4E00 and c <= 0x9FFF) or PUNCT[ch], p.title .. ": U+" .. string.format("%04X", c))
        if not distinct[c] then
          distinct[c] = true
          n = n + 1
        end
      end
    end
  end
  T.metric(APP, "distinct_chars", n, "code points")
end)

T.test("a known record parses", function()
  local p = E.get(book, 1)
  T.eq(p.title, "静夜思")
  T.eq(p.author, "李白")
  T.same(p.lines, {"床前明月光，疑是地上霜。", "举头望明月，低头思故乡。"})
  T.eq(E.get(book, 999), nil)
end)

T.test("daily pick is deterministic and cycles through every poem", function()
  local n = E.count(book)
  T.eq(E.daily_index(book, 20778), E.daily_index(book, 20778))
  local seen, count = {}, 0
  for day = 20778, 20778 + n - 1 do
    local i = E.daily_index(book, day)
    T.ok(i >= 1 and i <= n)
    if not seen[i] then
      seen[i] = true
      count = count + 1
    end
  end
  T.eq(count, n)
  T.ok(E.daily_index(book, 20778) ~= E.daily_index(book, 20779))
  T.ok(E.daily(book, -5), "days before 1970 work too")
end)

T.test("search", function()
  local li = E.search(book, "李白")
  T.ok(#li >= 6)
  T.eq(#E.search(book, "李白", 2), 2)
  T.ok(#E.search(book, "明月") >= 5)
  T.eq(#E.search(book, ""), 0)
  T.eq(#E.search(book, "不存在的句子"), 0)
end)

T.test("favourites by stable id", function()
  local a, b = E.get(book, 3), E.get(book, 10)
  local set = {[a.id] = true, [b.id] = true}
  local s = E.encode_favs(set)
  T.same(E.decode_favs(s), set)
  T.eq(E.find_id(book, a.id), 3)
  local all = {}
  for i = 1, E.count(book) do all[E.get(book, i).id] = true end
  T.ok(#E.encode_favs(all) < 700)
  T.same(E.decode_favs("zz,123"), {})
end)

T.test("wrap breaks after punctuation and keeps the text", function()
  local p
  for i = 1, E.count(book) do
    local q = E.get(book, i)
    if q.title:find("念奴娇", 1, true) then p = q end
  end
  for _, max in ipairs({6, 8, 12}) do
    for _, l in ipairs(p.lines) do
      local parts = E.wrap(l, max)
      T.eq(table.concat(parts), l)
      for _, part in ipairs(parts) do T.ok(utf8.len(part) <= max, part) end
    end
  end
  T.same(E.wrap("故垒西边，人道是，三国周郎赤壁。", 8), {"故垒西边，", "人道是，", "三国周郎赤壁。"})
  T.same(E.wrap("故垒西边，人道是，三国周郎赤壁。", 9), {"故垒西边，人道是，", "三国周郎赤壁。"})
end)

T.test("metrics", function()
  T.metric(APP, "data_bytes", #DATA, "bytes UTF-8")
  T.metric(APP, "data_kb_loaded", (T.module_kb("apps/" .. APP .. "/poems.lua")), "KiB")
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
  local m = T.measure(E.new, DATA)
  T.metric(APP, "index_kb", m.retained_kb, "KiB (offsets)")
  local m2 = T.measure(E.daily, book, 20778)
  T.metric(APP, "daily_instr", m2.instr, "VM instr")
end)
