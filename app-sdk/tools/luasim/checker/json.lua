-- json.lua: JSON for the checker's own Lua state (check_core.cpp). decode: objects, arrays, strings
-- (with \uXXXX and surrogate pairs), numbers, true/false/null (null -> json.null). encode: tables with
-- keys 1..n are arrays (json.array marks an empty one), other tables are objects with sorted keys
-- (deterministic output), integers stay integers.
local json = {null = setmetatable({}, {__tostring = function() return "null" end})}
local array_mt = {}
function json.array(t) return setmetatable(t or {}, array_mt) end

local escapes = {['"'] = '"', ['\\'] = '\\', ['/'] = '/', b = '\b', f = '\f', n = '\n', r = '\r', t = '\t'}

local function utf8char(cp)
  return utf8.char(cp)
end

function json.decode(s)
  local i = 1
  local function ws() i = s:find("[^ \t\r\n]", i) or #s + 1 end
  local function err(what) error(("json: %s at byte %d"):format(what, i), 0) end
  local value
  local function str()
    i = i + 1
    local out, n = {}, 0
    while true do
      local j = s:find('["\\]', i)
      if not j then err("unterminated string") end
      n = n + 1
      out[n] = s:sub(i, j - 1)
      if s:sub(j, j) == '"' then i = j + 1 break end
      local e = s:sub(j + 1, j + 1)
      if e == "u" then
        local cp = tonumber(s:sub(j + 2, j + 5), 16) or err("bad \\u escape")
        i = j + 6
        if cp >= 0xD800 and cp <= 0xDBFF and s:sub(i, i + 1) == "\\u" then
          local lo = tonumber(s:sub(i + 2, i + 5), 16)
          if lo and lo >= 0xDC00 and lo <= 0xDFFF then
            cp = 0x10000 + (cp - 0xD800) * 0x400 + (lo - 0xDC00)
            i = i + 6
          end
        end
        n = n + 1
        out[n] = utf8char(cp)
      else
        n = n + 1
        out[n] = escapes[e] or err("bad escape")
        i = j + 2
      end
    end
    return table.concat(out)
  end
  function value()
    ws()
    local c = s:sub(i, i)
    if c == "{" then
      local t = {}
      i = i + 1
      ws()
      if s:sub(i, i) == "}" then i = i + 1 return t end
      while true do
        ws()
        if s:sub(i, i) ~= '"' then err("object key expected") end
        local k = str()
        ws()
        if s:sub(i, i) ~= ":" then err("':' expected") end
        i = i + 1
        local v = value()
        if v ~= json.null then t[k] = v end  -- null members are absent (null is truthy otherwise)
        ws()
        local d = s:sub(i, i)
        i = i + 1
        if d == "}" then return t end
        if d ~= "," then err("',' or '}' expected") end
      end
    elseif c == "[" then
      local t, n = json.array(), 0
      i = i + 1
      ws()
      if s:sub(i, i) == "]" then i = i + 1 return t end
      while true do
        n = n + 1
        t[n] = value()
        ws()
        local d = s:sub(i, i)
        i = i + 1
        if d == "]" then return t end
        if d ~= "," then err("',' or ']' expected") end
      end
    elseif c == '"' then
      return str()
    elseif s:sub(i, i + 3) == "true" then i = i + 4 return true
    elseif s:sub(i, i + 4) == "false" then i = i + 5 return false
    elseif s:sub(i, i + 3) == "null" then i = i + 4 return json.null
    else
      local num = s:match("^-?%d+%.?%d*[eE]?[-+]?%d*", i)
      if not num or num == "" then err("unexpected character") end
      i = i + #num
      return math.tointeger(tonumber(num)) or tonumber(num)
    end
  end
  local ok, v = pcall(value)
  if not ok then return nil, v end
  return v
end

local function enc(v, out)
  local t = type(v)
  if v == nil or v == json.null then
    out[#out + 1] = "null"
  elseif t == "boolean" then
    out[#out + 1] = v and "true" or "false"
  elseif t == "number" then
    if math.type(v) == "integer" then out[#out + 1] = tostring(v)
    elseif v ~= v or v == math.huge or v == -math.huge then out[#out + 1] = "null"
    else out[#out + 1] = string.format("%.14g", v) end
  elseif t == "string" then
    out[#out + 1] = '"' .. v:gsub('[%c"\\]', function(c)
      local m = {['"'] = '\\"', ['\\'] = '\\\\', ['\n'] = '\\n', ['\r'] = '\\r', ['\t'] = '\\t'}
      return m[c] or string.format("\\u%04x", c:byte())
    end) .. '"'
  elseif t == "table" then
    local n, count = #v, 0
    for _ in pairs(v) do count = count + 1 end
    if getmetatable(v) == array_mt or (n > 0 and count == n) then
      out[#out + 1] = "["
      for k = 1, n do
        if k > 1 then out[#out + 1] = "," end
        enc(v[k], out)
      end
      out[#out + 1] = "]"
    else
      local keys = {}
      for k in pairs(v) do keys[#keys + 1] = tostring(k) end
      table.sort(keys)
      out[#out + 1] = "{"
      for k, key in ipairs(keys) do
        if k > 1 then out[#out + 1] = "," end
        enc(key, out)
        out[#out + 1] = ":"
        local val = v[key]
        if val == nil then val = v[tonumber(key)] end
        enc(val, out)
      end
      out[#out + 1] = "}"
    end
  else
    out[#out + 1] = "null"
  end
end

function json.encode(v)
  local out = {}
  enc(v, out)
  return table.concat(out)
end

return json
