-- unit-converter/engine.lua -- 单位换算 tables and conversion (S5 M1).
-- Single-file module: no require, no globals, no io/os/load.
--
-- Each category has a base unit (factor 1). A unit is {id, zh, sym, f} with
-- value_in_base = value * f, or an affine pair for temperatures. Factors are
-- the exact legal definitions where one exists (inch = 0.0254 m, pound =
-- 0.45359237 kg, US gallon = 3.785411784 L, 市制: 1 市尺 = 1/3 m,
-- 1 斤 = 0.5 kg, 1 亩 = 10000/15 m^2).

local M = {}

local C = {}
M.CATEGORIES = C

-- glyphs-ok: begin  (unit names and symbols: ink-units checks bobo.canvas.missing() and falls back to the symbol / id)
C[#C + 1] = {id = "length", zh = "长度", base = "m", units = {
  {id = "mm", zh = "毫米", sym = "mm", f = 0.001},
  {id = "cm", zh = "厘米", sym = "cm", f = 0.01},
  {id = "m", zh = "米", sym = "m", f = 1},
  {id = "km", zh = "千米", sym = "km", f = 1000},
  {id = "in", zh = "英寸", sym = "in", f = 0.0254},
  {id = "ft", zh = "英尺", sym = "ft", f = 0.3048},
  {id = "yd", zh = "码", sym = "yd", f = 0.9144},
  {id = "mi", zh = "英里", sym = "mi", f = 1609.344},
  {id = "nmi", zh = "海里", sym = "nmi", f = 1852},
  {id = "cun", zh = "市寸", sym = "寸", f = 1 / 30},
  {id = "chi", zh = "市尺", sym = "尺", f = 1 / 3},
  {id = "zhang", zh = "丈", sym = "丈", f = 10 / 3},
  {id = "li", zh = "市里", sym = "里", f = 500},
}}

C[#C + 1] = {id = "area", zh = "面积", base = "m2", units = {
  {id = "cm2", zh = "平方厘米", sym = "cm²", f = 1e-4},
  {id = "m2", zh = "平方米", sym = "m²", f = 1},
  {id = "ha", zh = "公顷", sym = "ha", f = 1e4},
  {id = "km2", zh = "平方千米", sym = "km²", f = 1e6},
  {id = "mu", zh = "亩", sym = "亩", f = 10000 / 15},
  {id = "ft2", zh = "平方英尺", sym = "ft²", f = 0.09290304},
  {id = "acre", zh = "英亩", sym = "ac", f = 4046.8564224},
}}

C[#C + 1] = {id = "volume", zh = "体积", base = "l", units = {
  {id = "ml", zh = "毫升", sym = "mL", f = 0.001},
  {id = "l", zh = "升", sym = "L", f = 1},
  {id = "m3", zh = "立方米", sym = "m³", f = 1000},
  {id = "usgal", zh = "美制加仑", sym = "gal", f = 3.785411784},
  {id = "ukgal", zh = "英制加仑", sym = "gal(UK)", f = 4.54609},
  {id = "usfloz", zh = "美制液量盎司", sym = "fl oz", f = 0.0295735295625},
  {id = "uscup", zh = "美制杯", sym = "cup", f = 0.2365882365},
}}

C[#C + 1] = {id = "mass", zh = "质量", base = "kg", units = {
  {id = "mg", zh = "毫克", sym = "mg", f = 1e-6},
  {id = "g", zh = "克", sym = "g", f = 0.001},
  {id = "kg", zh = "千克", sym = "kg", f = 1},
  {id = "t", zh = "吨", sym = "t", f = 1000},
  {id = "jin", zh = "斤", sym = "斤", f = 0.5},
  {id = "liang", zh = "两", sym = "两", f = 0.05},
  {id = "lb", zh = "磅", sym = "lb", f = 0.45359237},
  {id = "oz", zh = "盎司", sym = "oz", f = 0.028349523125},
  {id = "ct", zh = "克拉", sym = "ct", f = 0.0002},
}}

C[#C + 1] = {id = "temperature", zh = "温度", base = "c", units = {
  {id = "c", zh = "摄氏度", sym = "°C", f = 1},
  {id = "f", zh = "华氏度", sym = "°F",
    to_base = function(v) return (v - 32) * 5 / 9 end, from_base = function(v) return v * 9 / 5 + 32 end},
  {id = "k", zh = "开尔文", sym = "K",
    to_base = function(v) return v - 273.15 end, from_base = function(v) return v + 273.15 end},
}}

C[#C + 1] = {id = "speed", zh = "速度", base = "mps", units = {
  {id = "mps", zh = "米/秒", sym = "m/s", f = 1},
  {id = "kmh", zh = "千米/时", sym = "km/h", f = 1 / 3.6},
  {id = "mph", zh = "英里/时", sym = "mph", f = 0.44704},
  {id = "kn", zh = "节", sym = "kn", f = 1852 / 3600},
}}

C[#C + 1] = {id = "time", zh = "时间", base = "s", units = {
  {id = "s", zh = "秒", sym = "s", f = 1},
  {id = "min", zh = "分钟", sym = "min", f = 60},
  {id = "h", zh = "小时", sym = "h", f = 3600},
  {id = "d", zh = "天", sym = "d", f = 86400},
  {id = "wk", zh = "周", sym = "wk", f = 604800},
}}

C[#C + 1] = {id = "data", zh = "数据", base = "b", units = {
  {id = "bit", zh = "比特", sym = "bit", f = 0.125},
  {id = "b", zh = "字节", sym = "B", f = 1},
  {id = "kb", zh = "千字节", sym = "KB", f = 1e3},
  {id = "mb", zh = "兆字节", sym = "MB", f = 1e6},
  {id = "gb", zh = "吉字节", sym = "GB", f = 1e9},
  {id = "tb", zh = "太字节", sym = "TB", f = 1e12},
  {id = "kib", zh = "KiB", sym = "KiB", f = 1024},
  {id = "mib", zh = "MiB", sym = "MiB", f = 1048576},
  {id = "gib", zh = "GiB", sym = "GiB", f = 1073741824},
}}

C[#C + 1] = {id = "energy", zh = "能量", base = "j", units = {
  {id = "j", zh = "焦耳", sym = "J", f = 1},
  {id = "kj", zh = "千焦", sym = "kJ", f = 1000},
  {id = "cal", zh = "卡", sym = "cal", f = 4.184},
  {id = "kcal", zh = "千卡", sym = "kcal", f = 4184},
  {id = "kwh", zh = "千瓦时", sym = "kWh", f = 3.6e6},
}}
-- glyphs-ok: end

local BY_ID = {}
for _, cat in ipairs(C) do
  local units = {}
  for k, u in ipairs(cat.units) do
    u.index = k
    units[u.id] = u
  end
  BY_ID[cat.id] = {cat = cat, units = units}
end

function M.category(id) return BY_ID[id] and BY_ID[id].cat end
function M.unit(cat_id, unit_id) return BY_ID[cat_id] and BY_ID[cat_id].units[unit_id] end

function M.convert(value, cat_id, from_id, to_id)
  local from, to = M.unit(cat_id, from_id), M.unit(cat_id, to_id)
  if not from or not to then return nil, "unknown unit" end
  if type(value) ~= "number" or value ~= value then return nil, "not a number" end
  local base = from.to_base and from.to_base(value) or value * from.f
  local out = to.from_base and to.from_base(base) or base / to.f
  if out ~= out or out == math.huge or out == -math.huge then return nil, "out of range" end
  return out
end

-- Display: up to `sig` significant digits (default 10), no float noise,
-- scientific form for very large / small magnitudes.
function M.format(x, sig)
  sig = sig or 10
  if x ~= x or x == math.huge or x == -math.huge then return "—" end
  if x == 0 then return "0" end
  local ax = math.abs(x)
  if ax >= 1e12 or ax < 1e-6 then
    local s = string.format("%." .. (sig - 1) .. "e", x)
    local mant, exp = s:match("^(.-)e([%+%-]%d+)$")
    mant = mant:gsub("0+$", ""):gsub("%.$", "")
    return mant .. "e" .. tonumber(exp)
  end
  local s = string.format("%." .. sig .. "g", x)
  if s:find("%.") and not s:find("e") then s = s:gsub("0+$", ""):gsub("%.$", "") end
  return s
end

-- Every unit of a category converted from one value (the result list).
function M.table_for(value, cat_id, from_id)
  local cat = M.category(cat_id)
  if not cat then return nil end
  local rows = {}
  for _, u in ipairs(cat.units) do
    local v = M.convert(value, cat_id, from_id, u.id)
    rows[#rows + 1] = {unit = u, value = v, text = v and M.format(v) or "—"}
  end
  return rows
end

return M
