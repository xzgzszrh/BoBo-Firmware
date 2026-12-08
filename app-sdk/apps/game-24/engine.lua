-- game-24/engine.lua -- 24 点: exact solver, solvable deals, step-by-step
-- play (S5 M1). Single-file module: no require, no globals, no io/os/load;
-- dealing uses an injected rng (rng:int).
--
-- Arithmetic is exact: every value is a fraction {num, den} with den > 0 and
-- gcd 1, so 8 / (3 - 8 / 3) = 24 is found without float error.

local M = {}

local function gcd(a, b)
  a, b = math.abs(a), math.abs(b)
  while b ~= 0 do a, b = b, a % b end
  return a
end

local function frac(n, d)
  if d == 0 then return nil end
  if d < 0 then n, d = -n, -d end
  local g = gcd(n, d)
  if g > 1 then n, d = n // g, d // g end
  return n, d
end
M.frac = frac

-- a op b on fractions; nil on division by zero.
function M.apply(an, ad, op, bn, bd)
  if op == "+" then return frac(an * bd + bn * ad, ad * bd) end
  if op == "-" then return frac(an * bd - bn * ad, ad * bd) end
  if op == "*" then return frac(an * bn, ad * bd) end
  if op == "/" then
    if bn == 0 then return nil end
    return frac(an * bd, ad * bn)
  end
  error("24: bad operator " .. tostring(op), 2)
end

local PREC = {["+"] = 1, ["-"] = 1, ["*"] = 2, ["/"] = 2}
local SHOW = {["+"] = "+", ["-"] = "-", ["*"] = "×", ["/"] = "÷"}
M.SHOW = SHOW

local function wrap(e, p, need, right_strict)
  if p < need or (right_strict and p == need) then return "(" .. e .. ")" end
  return e
end

-- Allocation-free search: LN[k]/LD[k] hold the k values at depth k; the
-- chosen pair and operator per depth go to TI/TJ/TO, and the expression
-- text is built only once a solution is found.
local OPS = {"+", "-", "*", "/"}
local LN, LD, TI, TJ, TO = {}, {}, {}, {}, {}

local function search(k, tn, td)
  local vn, vd = LN[k], LD[k]
  if k == 1 then return vn[1] == tn and vd[1] == td end
  local nn, nd = LN[k - 1], LD[k - 1]
  for i = 1, k do
    for j = 1, k do
      if i ~= j then
        for o = 1, 4 do
          -- commutative + and *: each unordered pair once
          if not ((o == 1 or o == 3) and j < i) then
            local n, d = M.apply(vn[i], vd[i], OPS[o], vn[j], vd[j])
            if n then
              nn[1], nd[1] = n, d
              local r = 1
              for t = 1, k do
                if t ~= i and t ~= j then
                  r = r + 1
                  nn[r], nd[r] = vn[t], vd[t]
                end
              end
              TI[k], TJ[k], TO[k] = i, j, OPS[o]
              if search(k - 1, tn, td) then return true end
            end
          end
        end
      end
    end
  end
  return false
end

-- Replays the recorded choices with strings (same ordering as search).
local function expression(nums, k)
  local es, ps = {}, {}
  for i = 1, k do
    es[i] = tostring(nums[i])
    ps[i] = 3
  end
  for depth = k, 2, -1 do
    local i, j, op = TI[depth], TJ[depth], TO[depth]
    local p = PREC[op]
    local e = wrap(es[i], ps[i], p, false) .. SHOW[op] .. wrap(es[j], ps[j], p, op == "-" or op == "/")
    local ne, np = {e}, {p}
    for t = 1, depth do
      if t ~= i and t ~= j then
        ne[#ne + 1] = es[t]
        np[#np + 1] = ps[t]
      end
    end
    es, ps = ne, np
  end
  return es[1]
end

-- One expression reaching `target` (default 24) with all numbers, or nil.
function M.solve(nums, target)
  target = target or 24
  local k = #nums
  for d = 1, k do
    LN[d] = LN[d] or {}
    LD[d] = LD[d] or {}
  end
  for i = 1, k do
    LN[k][i], LD[k][i] = nums[i], 1
  end
  if not search(k, target, 1) then return nil end
  return expression(nums, k)
end

function M.is_solvable(nums, target)
  return M.solve(nums, target) ~= nil
end

-- Deals four card values 1..max (default 13) that can make the target
-- (opts.any = true also deals unsolvable hands, for a "can it be done?"
-- mode). Returns the values and the number of tries.
function M.deal(rng, opts)
  opts = opts or {}
  local max, target = opts.max or 13, opts.target or 24
  for tries = 1, 1000 do
    local nums = {rng:int(1, max), rng:int(1, max), rng:int(1, max), rng:int(1, max)}
    if opts.any or M.is_solvable(nums, target) then return nums, tries end
  end
  error("24: no solvable deal found")
end

-- ---------------------------------------------------- step-by-step play --
-- Like the card game on paper: pick two numbers and an operator, the result
-- replaces them; four numbers become one. Undo steps back.

function M.new_round(nums, target)
  local r = {target = target or 24, items = {}, history = {}}
  for i, v in ipairs(nums) do r.items[i] = {n = v, d = 1, label = tostring(v)} end
  return r
end

local function label(n, d)
  if d == 1 then return tostring(n) end
  return n .. "/" .. d
end
M.label = label

-- Combines items i and j (i op j). The result takes i's place, j goes away.
function M.combine(r, i, op, j)
  local a, b = r.items[i], r.items[j]
  if not a or not b or i == j then return false, "pick two numbers" end
  if not PREC[op] then return false, "bad operator" end
  local n, d = M.apply(a.n, a.d, op, b.n, b.d)
  if not n then return false, "不能除以 0" end
  local snapshot = {}
  for k, it in ipairs(r.items) do snapshot[k] = it end
  r.history[#r.history + 1] = snapshot
  local items = {}
  for k, it in ipairs(r.items) do
    if k == i then
      items[#items + 1] = {n = n, d = d, label = label(n, d)}
    elseif k ~= j then
      items[#items + 1] = it
    end
  end
  r.items = items
  return true
end

function M.undo(r)
  local h = r.history[#r.history]
  if not h then return false end
  r.history[#r.history] = nil
  r.items = h
  return true
end

-- "won", "lost" (one number left, not the target) or "playing".
function M.status(r)
  if #r.items > 1 then return "playing" end
  local it = r.items[1]
  if it.n == r.target and it.d == 1 then return "won" end
  return "lost"
end

return M
