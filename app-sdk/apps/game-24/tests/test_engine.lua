-- Tests for game-24/engine.lua (host only, deterministic).
local T = ...
local E = T.load("apps/game-24/engine.lua")
local R = T.load("luakit/rng.lua")
local APP = "game-24"

-- Independent checker: evaluates a displayed expression with exact
-- fractions (shunting-yard), so a solver answer is verified, not trusted.
local function eval_expr(s)
  s = s:gsub("×", "*"):gsub("÷", "/")
  local out, ops = {}, {}
  local prec = {["+"] = 1, ["-"] = 1, ["*"] = 2, ["/"] = 2}
  local function reduce()
    local op = table.remove(ops)
    local b = table.remove(out)
    local a = table.remove(out)
    local n, d = E.apply(a[1], a[2], op, b[1], b[2])
    assert(n, "division by zero in " .. s)
    out[#out + 1] = {n, d}
  end
  local i = 1
  while i <= #s do
    local c = s:sub(i, i)
    if c:match("%d") then
      local num = s:match("^%d+", i)
      out[#out + 1] = {tonumber(num), 1}
      i = i + #num
    else
      if c == "(" then
        ops[#ops + 1] = c
      elseif c == ")" then
        while ops[#ops] ~= "(" do reduce() end
        ops[#ops] = nil
      else
        while #ops > 0 and ops[#ops] ~= "(" and prec[ops[#ops]] >= prec[c] do reduce() end
        ops[#ops + 1] = c
      end
      i = i + 1
    end
  end
  while #ops > 0 do reduce() end
  return out[1][1], out[1][2]
end

local function uses_exactly(expr, nums)
  local got = {}
  for d in expr:gmatch("%d+") do got[#got + 1] = tonumber(d) end
  table.sort(got)
  local want = {table.unpack(nums)}
  table.sort(want)
  return table.concat(got, ",") == table.concat(want, ",")
end

T.test("static check", function()
  local bad = T.static_check("apps/" .. APP .. "/engine.lua")
  T.eq(#bad, 0, table.concat(bad, ", "))
end)

T.test("fractions are exact", function()
  T.same({E.apply(8, 1, "/", 3, 1)}, {8, 3})
  T.same({E.apply(3, 1, "-", 8, 3)}, {1, 3})
  T.same({E.apply(8, 1, "/", 1, 3)}, {24, 1})
  T.eq(E.apply(1, 1, "/", 0, 1), nil)
  T.same({E.frac(6, -4)}, {-3, 2})
end)

T.test("known hands", function()
  local cases = {
    {{3, 3, 8, 8}, true}, -- 8/(3-8/3)
    {{1, 5, 5, 5}, true}, -- 5*(5-1/5)
    {{4, 4, 10, 10}, true}, -- (10*10-4)/4
    {{1, 1, 1, 8}, true},
    {{1, 1, 1, 1}, false},
    {{1, 1, 1, 2}, false},
    {{13, 13, 13, 13}, false},
    {{6, 6, 6, 6}, true},
  }
  for _, c in ipairs(cases) do
    local expr = E.solve(c[1])
    T.eq(expr ~= nil, c[2], table.concat(c[1], ","))
    if expr then
      local n, d = eval_expr(expr)
      T.eq(n, 24, expr)
      T.eq(d, 1, expr)
      T.ok(uses_exactly(expr, c[1]), expr)
    end
  end
end)

T.test("1362 of the 1820 hands from 1..13 are solvable; every answer checks", function()
  local solvable, total = 0, 0
  for a = 1, 13 do
    for b = a, 13 do
      for c = b, 13 do
        for d = c, 13 do
          total = total + 1
          local nums = {a, b, c, d}
          local expr = E.solve(nums)
          if expr then
            solvable = solvable + 1
            local n, den = eval_expr(expr)
            if n ~= 24 or den ~= 1 or not uses_exactly(expr, nums) then
              error("bad answer " .. expr .. " for " .. table.concat(nums, ","))
            end
          end
        end
      end
    end
  end
  T.eq(total, 1820)
  T.eq(solvable, 1362)
end)

T.test("deal gives solvable hands, deterministic per seed", function()
  local rng = R.new(24)
  local max_tries = 0
  for _ = 1, 200 do
    local nums, tries = E.deal(rng)
    T.ok(E.is_solvable(nums))
    for _, v in ipairs(nums) do T.ok(v >= 1 and v <= 13) end
    if tries > max_tries then max_tries = tries end
  end
  T.same(E.deal(R.new(5)), E.deal(R.new(5)))
  T.metric(APP, "deal_tries_max_200", max_tries, "tries")
end)

T.test("step-by-step round: combine, undo, win / lose", function()
  local r = E.new_round({3, 3, 8, 8})
  T.ok(E.combine(r, 3, "/", 1)) -- 8/3 -> items: 8/3, 3, 8
  T.eq(r.items[1].label, "3")
  T.eq(#r.items, 3)
  local fr
  for _, it in ipairs(r.items) do if it.d == 3 then fr = it end end
  T.eq(fr.label, "8/3")
  -- find positions now
  local function pos(label) for k, it in ipairs(r.items) do if it.label == label then return k end end end
  T.ok(E.combine(r, pos("3"), "-", pos("8/3"))) -- 1/3
  T.ok(E.combine(r, pos("8"), "/", pos("1/3"))) -- 24
  T.eq(E.status(r), "won")
  T.ok(E.undo(r))
  T.eq(#r.items, 2)
  T.eq(E.status(r), "playing")
  T.ok(E.combine(r, 1, "+", 2))
  T.eq(E.status(r), "lost")
  local ok, why = E.combine(E.new_round({1, 0, 2, 3}), 1, "/", 2)
  T.eq(ok, false)
  T.eq(why, "不能除以 0")
  T.eq((E.combine(E.new_round({1, 2, 3, 4}), 1, "+", 1)), false)
end)

T.test("metrics", function()
  T.metric(APP, "module_kb", (T.module_kb("apps/" .. APP .. "/engine.lua")), "KiB")
  local worst, worst_alloc = 0, 0
  for _, nums in ipairs({{1, 1, 1, 1}, {13, 13, 13, 13}, {1, 1, 2, 2}, {3, 3, 8, 8}}) do
    local m = T.measure(E.solve, nums)
    if m.instr > worst then worst = m.instr end
    if m.alloc_kb > worst_alloc then worst_alloc = m.alloc_kb end
  end
  T.metric(APP, "solve_instr_max", worst, "VM instr (unsolvable hand = full search)")
  T.metric(APP, "solve_alloc_kb_max", worst_alloc, "KiB (GC off)")
end)
