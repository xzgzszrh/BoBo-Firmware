-- Tests for ink-ledger/src/ledger.lua (host only).
local T = ...
local L = T.load("apps/ink-ledger/src/ledger.lua")

T.test("static check", function()
  local bad = T.static_check("apps/ink-ledger/src/ledger.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("amount parsing and formatting", function()
  T.eq(L.cents("12"), 1200)
  T.eq(L.cents("12.5"), 1250)
  T.eq(L.cents("12.05"), 1205)
  T.eq(L.cents("0.01"), 1)
  T.eq(L.cents("0"), nil)
  T.eq(L.cents("1.234"), nil)
  T.eq(L.cents("."), nil)
  T.eq(L.cents("1234567890"), nil)
  T.eq(L.money(1205), "12.05")
  T.eq(L.money(0), "0.00")
  T.eq(L.money(123456789), "1234567.89")
end)

T.test("chunks stay under the store limit and decode back", function()
  local list = {}
  for i = 1, 300 do
    list[i] = {d = 20400 + i % 30, a = i * 101, k = i % 5 == 0 and 1 or 0, c = i % 8 + 1, n = i % 3 == 0 and "note;with,marks" or ""}
  end
  local ch = L.chunks(list)
  T.ok(#ch > 1)
  for _, s in ipairs(ch) do T.ok(#s <= 2048, "chunk " .. #s) end
  local back = L.decode(ch)
  T.eq(#back, 300)
  T.eq(back[7].a, 707)
  T.eq(back[3].n, "note with marks", "separators in notes become spaces")
  T.eq(back[300].k, 1)
end)

T.test("totals, categories by spending, newest first", function()
  local list = {
    {d = 10, a = 500, k = 0, c = 1, n = "a"}, {d = 12, a = 300, k = 0, c = 2, n = "b"},
    {d = 12, a = 900, k = 1, c = 1, n = "c"}, {d = 11, a = 250, k = 0, c = 2, n = "d"},
  }
  local out, inc, by, order = L.totals(list)
  T.eq(out, 1050)
  T.eq(inc, 900)
  T.eq(by[2], 550)
  T.same(order, {2, 1})
  L.sort(list)
  T.eq(list[1].n, "c")
  T.eq(list[2].n, "b")
  T.eq(list[4].n, "a")
end)
