-- checker.lua: static check of a light app's main.lua (app-sdk/ai/CHECKER.md). Runs in a plain Lua 5.5 state of
-- the firmware's own Lua (check_core.cpp); returns a JSON report.
--   1. bytes: size, bytecode, NUL, UTF-8                           (lua_invalid / lua_encoding, as the store's lua.ts)
--   2. syntax: load(source, "=main.lua", "t") = the device's parser (lua_syntax, the device's exact message)
--   3. a Lua 5.5 parser and scope analysis of the source, then rules: sandbox, bobo.* names / arguments / options
--      (lua-api.json), permissions, callbacks, globals, budgets, glyphs.
-- The parser trusts step 2 (only valid code reaches it); if it still fails, the report says so (lua_checker) and
-- the syntax verdict stands.
local json = ...
local M = {}

local G0 = {}  -- the standard library of this state = the device's (same Lua 5.5 sources, same libs)
for k, v in pairs(_G) do G0[k] = v end
local STD = {}
for _, lib in ipairs({"string", "table", "math", "utf8"}) do
  STD[lib] = {}
  for k in pairs(_G[lib]) do STD[lib][k] = true end
end

local function set(list) local s = {} for _, v in ipairs(list) do s[v] = true end return s end

local KEYWORDS = set{"and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto", "if", "in",
  "local", "nil", "not", "or", "repeat", "return", "then", "true", "until", "while"}
local OPS2 = set{"==", "~=", "<=", ">=", "//", "::", "<<", ">>", ".."}
local ESC = {a = "\a", b = "\b", f = "\f", n = "\n", r = "\r", t = "\t", v = "\v", ["\\"] = "\\", ['"'] = '"', ["'"] = "'"}

local FORBIDDEN = {
  io = "没有文件接口：存档用 bobo.state",
  os = "没有 os 库：时间用 bobo.time，退出用 bobo.exit()",
  debug = "没有 debug 库",
  package = "没有 package 库（也没有 require）",
  coroutine = "没有协程：长计算用 bobo.timer.after(0) 分片",
  load = "不能在运行时装载代码",
  loadfile = "不能在运行时装载代码",
  dofile = "不能在运行时装载代码",
  require = "没有模块系统：多文件开发用 bundle（luabundle / sim.bundle）拼成一个 main.lua",
  loadstring = "Lua 5.1 的 loadstring 在 5.5 里不存在，沙盒也不能装载代码",
  warn = "warn 被去掉了，用 print 或 bobo.log 写日志",
}
local LUA51 = {
  unpack = "Lua 5.5 里是 table.unpack", setfenv = "Lua 5.5 没有 setfenv", getfenv = "Lua 5.5 没有 getfenv",
  module = "Lua 5.5 没有 module()", ["table.getn"] = "用 #t", ["table.maxn"] = "Lua 5.5 没有 table.maxn",
  ["math.pow"] = "用 x ^ y", ["math.mod"] = "用 math.fmod 或 %", ["string.gfind"] = "用 string.gmatch",
  ["math.round"] = "没有 math.round：用 math.floor(x + 0.5)", ["table.foreach"] = "用 pairs",
}

-- ================================================================ lexer
local function lex(src)
  local toks, n = {}, 0
  local i, line, len = 1, 1, #src
  local function push(t, v, ln) n = n + 1 toks[n] = {t = t, v = v, line = ln} end
  if src:sub(1, 1) == "#" then i = src:find("\n", 1, true) or len + 1 end
  while i <= len do
    local c = src:sub(i, i)
    if c == "\n" then
      line = line + 1
      i = i + 1
    elseif c:match("%s") then
      i = i + 1
    elseif src:sub(i, i + 1) == "--" then
      local lvl = src:match("^%[(=*)%[", i + 2)
      if lvl then
        local close = "]" .. lvl .. "]"
        local e = src:find(close, i + 4 + #lvl, true) or len
        for _ in src:sub(i, e):gmatch("\n") do line = line + 1 end
        i = e + #close
      else
        i = src:find("\n", i, true) or len + 1
      end
    elseif c == "[" and src:match("^%[=*%[", i) then
      local lvl = src:match("^%[(=*)%[", i)
      local close = "]" .. lvl .. "]"
      local s0 = i + 2 + #lvl
      local e = src:find(close, s0, true) or len + 1
      local body = src:sub(s0, e - 1)
      if body:sub(1, 2) == "\r\n" then body = body:sub(3) elseif body:sub(1, 1) == "\n" then body = body:sub(2) end
      push("str", body, line)
      for _ in src:sub(i, e):gmatch("\n") do line = line + 1 end
      i = e + #close
    elseif c == '"' or c == "'" then
      local j, out, ln = i + 1, {}, line
      while j <= len do
        local ch = src:sub(j, j)
        if ch == c or ch == "\n" then break end
        if ch == "\\" then
          local e = src:sub(j + 1, j + 1)
          if e == "\n" then
            out[#out + 1] = "\n"
            line = line + 1
            j = j + 2
          elseif e == "z" then
            j = j + 2
            while j <= len and src:sub(j, j):match("%s") do
              if src:sub(j, j) == "\n" then line = line + 1 end
              j = j + 1
            end
          elseif e == "x" then
            out[#out + 1] = string.char(tonumber(src:sub(j + 2, j + 3), 16) or 63)
            j = j + 4
          elseif e == "u" then
            local hex = src:match("^{(%x+)}", j + 2) or "3f"
            local cp = tonumber(hex, 16)
            out[#out + 1] = cp <= 0x7FFFFFFF and utf8.char(cp) or "?"
            j = j + 4 + #hex
          elseif e:match("%d") then
            local d = src:match("^%d%d?%d?", j + 1)
            out[#out + 1] = string.char(tonumber(d) % 256)
            j = j + 1 + #d
          else
            out[#out + 1] = ESC[e] or e
            j = j + 2
          end
        else
          out[#out + 1] = ch
          j = j + 1
        end
      end
      push("str", table.concat(out), ln)
      i = j + 1
    elseif c:match("%d") or (c == "." and src:sub(i + 1, i + 1):match("%d")) then
      local num
      if src:match("^0[xX]", i) then
        num = src:match("^0[xX]%x*%.?%x*[pP][-+]?%d+", i) or src:match("^0[xX]%x*%.?%x*", i)
      else
        num = src:match("^%d*%.?%d*[eE][-+]?%d+", i) or src:match("^%d*%.?%d*", i)
      end
      push("num", num, line)
      i = i + #num
    elseif c:match("[%a_]") then
      local w = src:match("^[%w_]+", i)
      push(KEYWORDS[w] and "kw" or "name", w, line)
      i = i + #w
    else
      local op3, op2 = src:sub(i, i + 2), src:sub(i, i + 1)
      if op3 == "..." then push("op", op3, line) i = i + 3
      elseif OPS2[op2] then push("op", op2, line) i = i + 2
      else push("op", c, line) i = i + 1 end
    end
  end
  push("eof", "<eof>", line)
  return toks
end

-- ================================================================ parser (Lua 5.5)
local BINARY = {
  ["or"] = {1, 1}, ["and"] = {2, 2},
  ["<"] = {3, 3}, [">"] = {3, 3}, ["<="] = {3, 3}, [">="] = {3, 3}, ["~="] = {3, 3}, ["=="] = {3, 3},
  ["|"] = {4, 4}, ["~"] = {5, 5}, ["&"] = {6, 6}, ["<<"] = {7, 7}, [">>"] = {7, 7},
  [".."] = {9, 8}, ["+"] = {10, 10}, ["-"] = {10, 10},
  ["*"] = {11, 11}, ["/"] = {11, 11}, ["//"] = {11, 11}, ["%"] = {11, 11},
  ["^"] = {14, 13},
}
local UNARY_PRI = 12

local function parse(toks)
  local pos = 1
  local function tok(k) return toks[pos + (k or 0)] end
  local function fail(msg) error({parse = true, line = toks[pos].line, msg = msg}, 0) end
  local function is(v, k) local t = toks[pos + (k or 0)] return (t.t == "op" or t.t == "kw") and t.v == v end
  local function accept(v) if is(v) then pos = pos + 1 return true end end
  local function expect(v) if not accept(v) then fail("'" .. v .. "' expected near '" .. tostring(toks[pos].v) .. "'") end end
  local function name()
    local t = toks[pos]
    if t.t ~= "name" then fail("name expected near '" .. tostring(t.v) .. "'") end
    pos = pos + 1
    return t
  end
  local block, expr, body

  local function block_follow()
    local t = toks[pos]
    return t.t == "eof" or (t.t == "kw" and (t.v == "end" or t.v == "else" or t.v == "elseif" or t.v == "until"))
  end

  local function explist()
    local list = {expr()}
    while accept(",") do list[#list + 1] = expr() end
    return list
  end

  local function table_cons()
    local line = tok().line
    expect("{")
    local items = {}
    while not is("}") do
      if is("[") then
        pos = pos + 1
        local k = expr()
        expect("]")
        expect("=")
        items[#items + 1] = {kind = "expr", key = k, value = expr()}
      elseif tok().t == "name" and is("=", 1) then
        local k = name()
        pos = pos + 1
        items[#items + 1] = {kind = "named", key = k.v, line = k.line, value = expr()}
      else
        items[#items + 1] = {kind = "pos", value = expr()}
      end
      if not accept(",") and not accept(";") then break end
    end
    expect("}")
    return {k = "Table", items = items, line = line}
  end

  local function args()
    local t = tok()
    if is("(") then
      pos = pos + 1
      local list = is(")") and {} or explist()
      expect(")")
      return list
    elseif is("{") then
      return {table_cons()}
    elseif t.t == "str" then
      pos = pos + 1
      return {{k = "String", v = t.v, line = t.line}}
    end
    fail("function arguments expected")
  end

  local function primary()
    local t = tok()
    if t.t == "name" then
      pos = pos + 1
      return {k = "Name", name = t.v, line = t.line}
    elseif is("(") then
      pos = pos + 1
      local e = expr()
      expect(")")
      return {k = "Paren", e = e, line = t.line}
    end
    fail("unexpected symbol near '" .. tostring(t.v) .. "'")
  end

  local function suffixed()
    local e = primary()
    while true do
      local t = tok()
      if is(".") then
        pos = pos + 1
        local n = name()
        e = {k = "Index", obj = e, key = {k = "String", v = n.v, line = n.line}, line = n.line}
      elseif is("[") then
        pos = pos + 1
        local k = expr()
        expect("]")
        e = {k = "Index", obj = e, key = k, line = t.line}
      elseif is(":") then
        pos = pos + 1
        local n = name()
        e = {k = "Method", obj = e, name = n.v, args = args(), line = n.line}
      elseif is("(") or is("{") or t.t == "str" then
        e = {k = "Call", f = e, args = args(), line = t.line}
      else
        return e
      end
    end
  end

  local function simple()
    local t = tok()
    if t.t == "num" then pos = pos + 1 return {k = "Number", v = tonumber(t.v), line = t.line}
    elseif t.t == "str" then pos = pos + 1 return {k = "String", v = t.v, line = t.line}
    elseif is("nil") then pos = pos + 1 return {k = "Nil", line = t.line}
    elseif is("true") then pos = pos + 1 return {k = "True", line = t.line}
    elseif is("false") then pos = pos + 1 return {k = "False", line = t.line}
    elseif is("...") then pos = pos + 1 return {k = "Vararg", line = t.line}
    elseif is("{") then return table_cons()
    elseif is("function") then pos = pos + 1 return body(t.line, false)
    end
    return suffixed()
  end

  function expr(limit)
    limit = limit or 0
    local e
    local t = tok()
    if is("not") or is("-") or is("#") or is("~") then
      pos = pos + 1
      e = {k = "Unop", op = t.v, a = expr(UNARY_PRI), line = t.line}
    else
      e = simple()
    end
    while true do
      local op = tok()
      local pri = (op.t == "op" or op.t == "kw") and BINARY[op.v]
      if not pri or pri[1] <= limit then break end
      pos = pos + 1
      e = {k = "Binop", op = op.v, a = e, b = expr(pri[2]), line = op.line}
    end
    return e
  end

  function body(line, method)
    expect("(")
    local params, vararg = {}, false
    if method then params[1] = {name = "self", line = line} end
    if not is(")") then
      repeat
        if is("...") then pos = pos + 1 vararg = true break end
        local n = name()
        params[#params + 1] = {name = n.v, line = n.line}
      until not accept(",")
    end
    expect(")")
    local b = block()
    local last = tok().line
    expect("end")
    return {k = "Function", params = params, vararg = vararg, body = b, line = line, last = last}
  end

  local function attrib()
    if is("<") then
      pos = pos + 1
      local a = name().v
      expect(">")
      return a
    end
  end

  local function statement()
    local t = tok()
    local line = t.line
    if accept(";") then return nil end
    if is("::") then pos = pos + 1 local n = name() expect("::") return {k = "Label", name = n.v, line = line} end
    if accept("break") then return {k = "Break", line = line} end
    if accept("goto") then return {k = "Goto", name = name().v, line = line} end
    if accept("do") then local b = block() expect("end") return {k = "Do", body = b, line = line} end
    if accept("while") then
      local c = expr()
      expect("do")
      local b = block()
      expect("end")
      return {k = "While", cond = c, body = b, line = line}
    end
    if accept("repeat") then
      local b = block()
      expect("until")
      return {k = "Repeat", body = b, cond = expr(), line = line}
    end
    if accept("if") then
      local conds, bodies = {expr()}, {}
      expect("then")
      bodies[1] = block()
      local orelse
      while true do
        if accept("elseif") then
          conds[#conds + 1] = expr()
          expect("then")
          bodies[#bodies + 1] = block()
        elseif accept("else") then
          orelse = block()
          expect("end")
          break
        else
          expect("end")
          break
        end
      end
      return {k = "If", conds = conds, bodies = bodies, orelse = orelse, line = line}
    end
    if accept("for") then
      local n1 = name()
      if accept("=") then
        local a = expr()
        expect(",")
        local b = expr()
        local c = accept(",") and expr() or nil
        expect("do")
        local blk = block()
        expect("end")
        return {k = "NumFor", var = n1.v, vline = n1.line, start = a, stop = b, step = c, body = blk, line = line}
      end
      local names = {{name = n1.v, line = n1.line}}
      while accept(",") do local n = name() names[#names + 1] = {name = n.v, line = n.line} end
      expect("in")
      local exprs = explist()
      expect("do")
      local blk = block()
      expect("end")
      return {k = "GenFor", names = names, exprs = exprs, body = blk, line = line}
    end
    if accept("function") then
      local n = name()
      local target = {k = "Name", name = n.v, line = n.line}
      local method = false
      while is(".") do
        pos = pos + 1
        local f = name()
        target = {k = "Index", obj = target, key = {k = "String", v = f.v, line = f.line}, line = f.line}
      end
      if accept(":") then
        local f = name()
        target = {k = "Index", obj = target, key = {k = "String", v = f.v, line = f.line}, line = f.line}
        method = true
      end
      return {k = "FuncStat", target = target, func = body(line, method), line = line}
    end
    if accept("local") then
      if accept("function") then
        local n = name()
        return {k = "LocalFunction", name = n.v, func = body(line, false), line = line}
      end
      local names = {}
      repeat
        local n = name()
        names[#names + 1] = {name = n.v, line = n.line, attrib = attrib()}
      until not accept(",")
      local exprs = accept("=") and explist() or {}
      return {k = "Local", names = names, exprs = exprs, line = line}
    end
    if accept("return") then
      local exprs = (block_follow() or is(";")) and {} or explist()
      accept(";")
      return {k = "Return", exprs = exprs, line = line}
    end
    -- Lua 5.5 "global" (not reserved with LUA_COMPAT_GLOBAL): a declaration when followed by a name,
    -- 'function', an attribute or '*'.
    if t.t == "name" and t.v == "global" then
      local n2 = tok(1)
      if (n2.t == "kw" and n2.v == "function") or n2.t == "name" or (n2.t == "op" and (n2.v == "<" or n2.v == "*")) then
        pos = pos + 1
        if accept("function") then
          local n = name()
          return {k = "GlobalFunction", name = n.v, func = body(line, false), line = line}
        end
        attrib()
        if accept("*") then return {k = "Global", star = true, names = {}, line = line} end
        local names = {}
        repeat
          local n = name()
          attrib()
          names[#names + 1] = {name = n.v, line = n.line}
        until not accept(",")
        local exprs = accept("=") and explist() or nil
        return {k = "Global", names = names, exprs = exprs, line = line}
      end
    end
    local e = suffixed()
    if is("=") or is(",") then
      local targets = {e}
      while accept(",") do targets[#targets + 1] = suffixed() end
      expect("=")
      return {k = "Assign", targets = targets, exprs = explist(), line = line}
    end
    return {k = "CallStat", e = e, line = line}
  end

  function block()
    local stats = {}
    while not block_follow() do
      local is_return = is("return")
      local s = statement()
      if s then stats[#stats + 1] = s end
      if is_return then break end
    end
    return stats
  end

  local chunk = block()
  if tok().t ~= "eof" then fail("'<eof>' expected near '" .. tostring(tok().v) .. "'") end
  return chunk
end

-- ================================================================ analysis
local function levenshtein(a, b)
  local la, lb = #a, #b
  if math.abs(la - lb) > 3 then return 99 end
  local prev = {}
  for j = 0, lb do prev[j] = j end
  for i = 1, la do
    local cur = {[0] = i}
    for j = 1, lb do
      cur[j] = math.min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a:sub(i, i) == b:sub(j, j) and 0 or 1))
    end
    prev = cur
  end
  return prev[lb]
end

local function closest(name, candidates)
  local best, bd
  for _, c in ipairs(candidates) do
    local d = levenshtein(name, c)
    if not bd or d < bd then best, bd = c, d end
  end
  return bd and bd <= 2 and best or nil
end

function M.run(source, manifest_json, api_json, glyph_text)
  local issues = {}
  local function add(level, code, message, line, hint)
    issues[#issues + 1] = {level = level, code = code, message = message, line = line, hint = hint}
  end
  local manifest = json.decode(manifest_json or "{}") or {}
  if type(manifest) ~= "table" then manifest = {} end
  local api = json.decode(api_json or "{}") or {}
  if type(api) ~= "table" then api = {} end
  local summary = {size = #source, lines = 0, permissions = json.array(), uses = json.array(), api = json.array(),
                   globals = {written = json.array(), read = json.array()}}
  local function report()
    local ok = true
    for _, i in ipairs(issues) do if i.level == "error" then ok = false end end
    table.sort(issues, function(a, b)
      local la, lb = a.line or 0, b.line or 0
      if la ~= lb then return la < lb end
      return a.code < b.code
    end)
    return json.encode({ok = ok, issues = json.array(issues), summary = summary, checker = "luasim-check 1"})
  end

  -- 1. bytes --------------------------------------------------------------------------------------
  local limit = (api.limits and api.limits.source_bytes) or 65536
  if #source == 0 or #source > limit then
    add("error", "lua_invalid", ("main.lua 有 %d 字节；轻应用的源码是 1–%d 字节（多文件打包后也不能超过 64 KB）"):format(#source, limit), nil,
        "删掉不用的代码和长注释，或者把数据表压缩")
    return report()
  end
  if source:sub(1, 4) == "\27Lua" then
    add("error", "lua_invalid", "main.lua 是预编译的 Lua 字节码；设备只运行源码", nil)
    return report()
  end
  if source:find("\0", 1, true) then
    add("error", "lua_invalid", "main.lua 里有 NUL 字节，不是 Lua 源码文本", nil)
    return report()
  end
  if source:sub(1, 3) == "\239\187\191" then source = source:sub(4) end
  if not utf8.len(source) then
    add("warning", "lua_encoding", "main.lua 不是合法的 UTF-8；字符串里的中文在设备上会显示成乱码", nil, "以 UTF-8 保存文件")
  end
  local _, nl = source:gsub("\n", "")
  summary.lines = nl + 1

  -- 2. syntax: the device's own parser ------------------------------------------------------------
  local chunk, err = load(source, "=main.lua", "t", {})
  if not chunk then
    local line, msg = tostring(err):match("^main%.lua:(%d+):%s*(.*)$")
    add("error", "lua_syntax", "语法错误：" .. (msg or tostring(err)), tonumber(line),
        "设备上的 Lua 5.5 解析器给出的原话；行号指向出错位置或其后第一个记号")
    return report()
  end

  -- 3. parse + analyse ------------------------------------------------------------------------------
  local okp, ast = pcall(function() return parse(lex(source)) end)
  if not okp then
    add("note", "lua_checker", "检查器没能分析这份源码（语法没有问题，设备能运行）：" ..
        (type(ast) == "table" and (ast.msg .. "，第 " .. ast.line .. " 行") or tostring(ast)), nil)
    return report()
  end

  -- API tables
  local FUNCS, MODULES, CONSTS, ALIASES = {}, {}, {}, api.aliases or {}
  for _, f in ipairs(api.functions or {}) do FUNCS[f.name] = f end
  for m in pairs(api.modules or {}) do MODULES[m] = true end
  for _, c in ipairs(api.constants or {}) do CONSTS[c.name] = c end
  for a in pairs(ALIASES) do MODULES[a] = true end
  local api_level = api.api_level or 7
  local enums = api.enums or {}
  local function canonical(path)
    for a, b in pairs(ALIASES) do
      if path == a or path:sub(1, #a + 1) == a .. "." then return b .. path:sub(#a + 1), a end
    end
    return path
  end
  local function members(prefix)
    local out = {}
    for n in pairs(FUNCS) do if n:match("^" .. prefix:gsub("%.", "%%.") .. "%.[%w_]+$") then out[#out + 1] = n:sub(#prefix + 2) end end
    for n in pairs(MODULES) do if n:match("^" .. prefix:gsub("%.", "%%.") .. "%.[%w_]+$") then out[#out + 1] = n:sub(#prefix + 2) end end
    for n in pairs(CONSTS) do if n:match("^" .. prefix:gsub("%.", "%%.") .. "%.[%w_]+$") then out[#out + 1] = n:sub(#prefix + 2) end end
    table.sort(out)
    return out
  end

  local removed = set(api.sandbox and api.sandbox.removed or {"dofile", "loadfile", "load", "require", "warn"})
  local BUILTIN = {bobo = true}
  for k in pairs(G0) do if not removed[k] and not FORBIDDEN[k] then BUILTIN[k] = true end end

  local declared = {}
  for _, p in ipairs(type(manifest.permissions) == "table" and manifest.permissions or {}) do
    local nm = type(p) == "string" and p or (type(p) == "table" and p.name) or nil
    if nm == "reader" then nm = "reader.open" end
    if nm then declared[nm] = true summary.permissions[#summary.permissions + 1] = nm end
  end
  local manifest_api = math.tointeger(tonumber(manifest.api)) or 7
  if manifest_api > api_level then
    add("error", "lua_api_level", ("清单要求 API %d，所选固件 schema 是 API %d"):format(manifest_api, api_level))
  end

  -- glyph_text: ai/font-base-glyphs.txt (characters, one line each) followed by ai/font-system-coverage.txt
  -- (lines of U+XXXX / U+XXXX-YYYY ranges); # lines are comments.
  local glyphs, ranges = {}, {}
  local base_line = 0
  for l in (glyph_text or ""):gmatch("[^\n]+") do
    if l:sub(1, 1) ~= "#" then
      base_line = base_line + 1
      if l:match("^U%+%x") then
        for a, b in l:gmatch("U%+(%x+)%-?(%x*)") do
          ranges[#ranges + 1] = {tonumber(a, 16), tonumber(b ~= "" and b or a, 16)}
        end
      else
        for _, cp in utf8.codes(l) do glyphs[cp] = true end
      end
    end
  end
  table.sort(ranges, function(x, y) return x[1] < y[1] end)
  local function drawable(cp)
    if glyphs[cp] then return true end
    local lo, hi = 1, #ranges
    while lo <= hi do
      local mid = (lo + hi) // 2
      local r = ranges[mid]
      if cp < r[1] then hi = mid - 1 elseif cp > r[2] then lo = mid + 1 else return true end
    end
    return false
  end
  local have_glyphs = base_line > 0

  -- state
  local scopes = {}
  local loop_depth, fn_depth = 0, 0
  local gwrites, greads, gdeclared = {}, {}, {}
  local uses_perm, api_used = {}, {}
  local has_commit = false
  local timer_sites, region_in_loop = 0, {}
  local strings = {}
  local reported_api = {}

  local function push_scope() scopes[#scopes + 1] = {} end
  local function pop_scope() scopes[#scopes] = nil end
  local function declare(name, line, val) scopes[#scopes][name] = {name = name, line = line, val = val} end
  local function lookup(name)
    for i = #scopes, 1, -1 do
      local v = scopes[i][name]
      if v then return v end
    end
  end

  local walk_expr, walk_block, walk_function

  -- A literal's Lua type, or nil when unknown.
  local function lit_type(e)
    if not e then return nil end
    local k = e.k
    if k == "String" then return "string" elseif k == "Number" then return "number"
    elseif k == "True" or k == "False" then return "boolean" elseif k == "Nil" then return "nil"
    elseif k == "Table" then return "table" elseif k == "Function" then return "function" end
  end

  local function type_ok(expected, e)
    local lt = lit_type(e)
    if not lt or not expected then return true end
    for t in expected:gmatch("[^|]+") do
      if t == "any" then return true end
      if t == lt then return true end
      if (t == "integer" or t == "number") and lt == "number" then return true end
      if (t == "integer" or t == "number") and lt == "string" and tonumber(e.v) then return true end
      if t == "string" and lt == "number" then return true end
      if t == "ink" and (lt == "string" or lt == "boolean") then return true end
      if t == "font" and lt == "string" then return true end
    end
    return false
  end

  local function enum_values(p)
    if p.values then return p.values end
    if p.type == "ink" then return enums.ink end
    if p.type == "font" then return enums.font end
  end

  local function check_value(where, p, e, line, hard)
    if not e then return end
    if not type_ok(p.type, e) then
      add("error", "lua_api_args", ("%s：%s 要 %s，这里给的是 %s"):format(where, p.name or "参数", p.type, lit_type(e)), line)
      return
    end
    local vals = enum_values(p)
    if vals and e.k == "String" then
      local found = false
      for _, v in ipairs(vals) do if v == e.v then found = true end end
      if not found then
        local raises = hard or p.type == "ink" or p.type == "font"
        add(raises and "error" or "warning", raises and "lua_api_args" or "lua_api_option",
            ("%s：%s 不能是 \"%s\"（可选：%s）"):format(where, p.name or "参数", e.v, table.concat(vals, " / ")), line,
            raises and "运行到这里会报错并结束应用" or "这个值会被忽略")
      end
    end
  end

  local function check_call(path, f, args, line, method)
    local name = f.name
    api_used[name] = true
    if f.permission then uses_perm[f.permission] = uses_perm[f.permission] or line end
    if name == "bobo.canvas.commit" or name == "bobo.ui.show" then has_commit = true end
    if name == "bobo.timer.after" then
      timer_sites = timer_sites + 1
      if loop_depth > 0 then
        add("warning", "lua_budget_timers", "在循环里调用 bobo.timer.after：同时最多 8 个计时器，第 9 个返回 nil, \"limit\"", line,
            "用一个计时器驱动多件事（K.after 也一样），到点后再排下一次")
      end
    end
    if (name == "bobo.ui.region" or name == "bobo.ui.button") and loop_depth > 0 then region_in_loop[#region_in_loop + 1] = line end
    if (f.since or 7) > manifest_api then
      add("error", "lua_api_level", ("%s 是 API %d 的接口，app.json 的 api 是 %d"):format(name, f.since, manifest_api), line,
          ("明确针对该固件时把 app.json 的 api 改成 %d；旧固件不能安装这样的包"):format(f.since))
    end
    if f.status == "stub" and not reported_api["stub:" .. name] then
      reported_api["stub:" .. name] = true
      add("note", "lua_api_stub", ("%s 在当前固件上返回 nil, \"unavailable\"：要处理失败分支"):format(name), line)
    end
    if f.deprecated and not reported_api["dep:" .. name] then
      reported_api["dep:" .. name] = true
      add("note", "lua_api_deprecated", ("%s 不推荐：%s"):format(name, f.deprecated), line)
    end
    if method then
      add("error", "lua_api_args", ("%s 要用 . 调用，不能用 :（冒号会把模块表当成第一个参数）"):format(name), line)
      return
    end
    local params = f.params or {}
    local nargs = #args
    local open = nargs > 0 and (args[nargs].k == "Call" or args[nargs].k == "Method" or args[nargs].k == "Vararg")
    local required = 0
    for _, p in ipairs(params) do if p.required then required = math.max(required, p.index) end end
    if not open and nargs < required then
      local missing = {}
      for _, p in ipairs(params) do if p.required and p.index > nargs then missing[#missing + 1] = p.name end end
      add("error", "lua_api_args", ("%s 少了参数：%s"):format(name, table.concat(missing, "、")), line,
          "调用会报 bad argument 并结束应用")
    end
    if f.vararg then
      -- print-like: any number of arguments
    elseif not open and nargs > #params and #params > 0 then
      add("warning", "lua_api_args", ("%s 只接受 %d 个参数，多给的 %d 个被忽略"):format(name, #params, nargs - #params), line)
    elseif not open and nargs > 0 and #params == 0 then
      add("warning", "lua_api_args", ("%s 不接受参数"):format(name), line)
    end
    for _, p in ipairs(params) do
      local e = args[p.index]
      if e then
        if e.k == "Nil" and p.required then
          add("error", "lua_api_args", ("%s：%s 不能是 nil"):format(name, p.name), line)
        else
          check_value(name, p, e, e.line or line)
        end
        if p.fields and e.k == "Table" then
          for _, item in ipairs(e.items) do
            if item.kind == "named" then
              local fp = p.fields[item.key]
              if not fp then
                local known = {}
                for k in pairs(p.fields) do known[#known + 1] = k end
                table.sort(known)
                local near = closest(item.key, known)
                add("warning", "lua_api_option", ("%s 不认识选项 %s（可用：%s）"):format(name, item.key, table.concat(known, " ")),
                    item.line or line, near and ("是不是 " .. near .. "？") or "这个选项会被忽略")
              else
                local hard = (name == "bobo.canvas.commit" and item.key == "mode")
                check_value(name, {name = item.key, type = fp.type, values = fp.values}, item.value, item.line or line, hard)
                if fp.items and item.value.k == "Table" then
                  local allowed = set(fp.items)
                  for _, el in ipairs(item.value.items) do
                    if el.kind == "pos" and el.value.k == "String" then
                      local v = el.value.v
                      if not allowed[v] then
                        add("error", "lua_api_args", ("%s.%s 不支持 %s（支持 %s）"):format(name, item.key, v,
                            table.concat(fp.items, " / ")), el.value.line or line)
                      elseif name == "bobo.buttons.claim" and item.key == "keys" and v ~= "up" and v ~= "down" and v ~= "confirm" then
                        add("error", "lua_key_profile", "此固件接口认识 " .. v .. "，但三键应用只使用 up / down / confirm", el.value.line or line)
                      end
                    end
                  end
                end
                if fp.type == "integer" and item.value.k == "String" and not tonumber(item.value.v) then
                  -- covered by type_ok
                end
              end
            end
          end
        end
      end
    end
  end

  -- Abstract values: {path = "bobo.canvas"} (API / standard library), {tbl = {fields}}, {fn = node}.
  local function index_value(obj, key, line, is_call)
    if not obj or not key then return nil end
    if obj.tbl then return obj.tbl.fields[key] end
    if not obj.path then return nil end
    local path = obj.path .. "." .. key
    local lib = obj.path
    if STD[lib] then
      if removed[lib .. "." .. key] then
        add("error", "lua_forbidden", ("用到了 %s.%s：沙盒去掉了它（设备不收字节码）"):format(lib, key), line)
        return nil
      end
      if not STD[lib][key] then
        local full = lib .. "." .. key
        if lib == "string" and key == "dump" then
          add("error", "lua_forbidden", "用到了 string.dump：沙盒去掉了它（设备不收字节码）", line)
        elseif LUA51[full] then
          add("error", "lua_undefined", ("%s 不存在：%s"):format(full, LUA51[full]), line)
        else
          local known = {}
          for k in pairs(STD[lib]) do known[#known + 1] = k end
          table.sort(known)
          local near = closest(key, known)
          add("error", "lua_undefined", ("%s 不存在（Lua 5.5 的 %s 库没有 %s）"):format(full, lib, key), line,
              near and ("是不是 " .. lib .. "." .. near .. "？") or nil)
        end
        return nil
      end
      return {path = path, std = true}
    end
    if lib == "bobo" or lib:sub(1, 5) == "bobo." then
      local canon, alias = canonical(path)
      if alias and not reported_api["alias:" .. alias] then
        reported_api["alias:" .. alias] = true
        add("note", "lua_api_deprecated", ("%s 是旧名，新代码用 %s"):format(alias, ALIASES[alias]), line)
      end
      if FUNCS[canon] then return {path = canon, api = FUNCS[canon]} end
      if MODULES[canon] or CONSTS[canon] then return {path = canon} end
      if not reported_api["unknown:" .. canon] then
        reported_api["unknown:" .. canon] = true
        local parent = canonical(obj.path)
        local near = closest(key, members(parent))
        add("error", "lua_api_unknown", ("%s 不存在（%s 里没有 %s）"):format(path, parent, key), line,
            near and ("是不是 " .. parent .. "." .. near .. "？") or ("可用：" .. table.concat(members(parent), " ")))
      end
      return nil
    end
    return nil
  end

  local function global_value(name, line, is_call)
    if FORBIDDEN[name] then
      add("error", "lua_forbidden", ("用到了 %s：%s。轻应用的沙盒里没有它，运行到这里会报错并结束应用"):format(name, FORBIDDEN[name]), line)
      return nil
    end
    if LUA51[name] then
      add("error", "lua_undefined", ("%s 不存在：%s"):format(name, LUA51[name]), line)
      return nil
    end
    if name == "bobo" or STD[name] then return {path = name} end
    if BUILTIN[name] then return {path = name, builtin = true} end
    local r = greads[name]
    if not r then
      r = {line = line, called = false}
      greads[name] = r
    end
    if is_call then r.called = r.called or line end
    return nil
  end

  function walk_expr(e, is_call)
    if not e then return nil end
    local k = e.k
    if k == "Name" then
      local v = lookup(e.name)
      if v then return v.val end
      return global_value(e.name, e.line, is_call)
    elseif k == "Index" then
      local obj = walk_expr(e.obj)
      local key = e.key.k == "String" and e.key.v or nil
      if not key then walk_expr(e.key) end
      return index_value(obj, key, e.line, is_call)
    elseif k == "Call" then
      local f = walk_expr(e.f, true)
      local isprint = f and (f.path == "print" or f.path == "bobo.log")
      for _, a in ipairs(e.args) do
        if isprint and a.k == "String" then a.logged = true end
        walk_expr(a)
      end
      if f and f.api then check_call(f.path, f.api, e.args, e.line, false) end
      if f and f.path == "collectgarbage" then
        local a = e.args[1]
        if a and a.k == "String" and a.v ~= "count" and a.v ~= "collect" and a.v ~= "step" then
          add("error", "lua_forbidden", ("collectgarbage(\"%s\")：只接受 \"count\"、\"collect\"、\"step\""):format(a.v), e.line)
        end
      end
      if f and f.fn then return f.fn.ret end
      return nil
    elseif k == "Method" then
      local obj = walk_expr(e.obj)
      for _, a in ipairs(e.args) do walk_expr(a) end
      if obj and obj.path and (obj.path == "bobo" or obj.path:sub(1, 5) == "bobo.") then
        local v = index_value(obj, e.name, e.line, true)
        if v and v.api then check_call(v.path, v.api, e.args, e.line, true) end
      end
      return nil
    elseif k == "Function" then
      walk_function(e)
      return {fn = e}
    elseif k == "Table" then
      local fields = {}
      for _, item in ipairs(e.items) do
        if item.kind == "expr" then walk_expr(item.key) end
        local v = walk_expr(item.value)
        if item.kind == "named" then fields[item.key] = v or {any = true} end
      end
      return {tbl = {fields = fields}, node = e}
    elseif k == "Binop" then
      walk_expr(e.a)
      walk_expr(e.b)
      return nil
    elseif k == "Unop" then
      walk_expr(e.a)
      return nil
    elseif k == "Paren" then
      return walk_expr(e.e)
    elseif k == "String" then
      if not e.logged then strings[#strings + 1] = e end
      return nil
    end
    return nil
  end

  local function assign(target, val, line)
    if target.k == "Name" then
      local v = lookup(target.name)
      if v then
        v.val = val
      else
        if FORBIDDEN[target.name] or target.name == "bobo" or STD[target.name] then
          add("warning", "lua_global_leak", ("给全局的 %s 赋值会覆盖系统提供的表"):format(target.name), line)
        end
        if not gwrites[target.name] then gwrites[target.name] = line end
      end
    elseif target.k == "Index" then
      local obj = walk_expr(target.obj)
      local key = target.key.k == "String" and target.key.v or nil
      if not key then walk_expr(target.key) end
      if obj and obj.tbl and key then obj.tbl.fields[key] = val or {any = true} end
      if obj and obj.path and (obj.path == "bobo" or obj.path:sub(1, 5) == "bobo.") then
        add("warning", "lua_api_write", ("不要往 %s 里写东西（改的是系统接口表）"):format(obj.path), line)
      end
    end
  end

  local function contains_exit(stats)
    for _, s in ipairs(stats) do
      if s.k == "Break" or s.k == "Return" or s.k == "Goto" then return true end
      if s.k == "If" then
        for _, b in ipairs(s.bodies) do if contains_exit(b) then return true end end
        if s.orelse and contains_exit(s.orelse) then return true end
      elseif s.k == "Do" and contains_exit(s.body) then return true end
    end
    return false
  end

  local function walk_stat(s)
    local k = s.k
    if k == "Local" then
      local vals = {}
      for i, e in ipairs(s.exprs) do vals[i] = walk_expr(e) end
      for i, n in ipairs(s.names) do
        if n.attrib and n.attrib ~= "const" and n.attrib ~= "close" then
          add("error", "lua_syntax", ("未知的属性 <%s>"):format(n.attrib), n.line)
        end
        declare(n.name, n.line, vals[i])
      end
    elseif k == "LocalFunction" then
      declare(s.name, s.line, {fn = s.func})
      walk_function(s.func)
    elseif k == "FuncStat" then
      local val = {fn = s.func}
      if s.target.k == "Name" then
        assign(s.target, val, s.line)
      else
        assign(s.target, val, s.line)
      end
      walk_function(s.func)
    elseif k == "GlobalFunction" then
      gdeclared[s.name] = s.line
      gwrites[s.name] = gwrites[s.name] or s.line
      walk_function(s.func)
    elseif k == "Global" then
      for _, n in ipairs(s.names) do gdeclared[n.name] = n.line end
      if s.exprs then
        for _, e in ipairs(s.exprs) do walk_expr(e) end
        for _, n in ipairs(s.names) do gwrites[n.name] = gwrites[n.name] or n.line end
      end
    elseif k == "Assign" then
      local vals = {}
      for i, e in ipairs(s.exprs) do vals[i] = walk_expr(e) end
      for i, t in ipairs(s.targets) do assign(t, vals[i], s.line) end
    elseif k == "CallStat" then
      walk_expr(s.e)
    elseif k == "Do" then
      push_scope()
      walk_block(s.body)
      pop_scope()
    elseif k == "While" then
      walk_expr(s.cond)
      if s.cond.k == "True" and not contains_exit(s.body) then
        add("warning", "lua_budget_loop", "while true 循环里没有 break / return：回调会一直跑到超出 500 万条指令的预算，应用被结束", s.line,
            "事件驱动：每次回调做完一件事就返回；长计算用 bobo.timer.after(0) 分片")
      end
      loop_depth = loop_depth + 1
      push_scope()
      walk_block(s.body)
      pop_scope()
      loop_depth = loop_depth - 1
    elseif k == "Repeat" then
      loop_depth = loop_depth + 1
      push_scope()
      walk_block(s.body)
      walk_expr(s.cond)
      pop_scope()
      loop_depth = loop_depth - 1
    elseif k == "If" then
      for i, c in ipairs(s.conds) do
        walk_expr(c)
        push_scope()
        walk_block(s.bodies[i])
        pop_scope()
      end
      if s.orelse then
        push_scope()
        walk_block(s.orelse)
        pop_scope()
      end
    elseif k == "NumFor" then
      walk_expr(s.start)
      walk_expr(s.stop)
      walk_expr(s.step)
      loop_depth = loop_depth + 1
      push_scope()
      declare(s.var, s.vline, nil)
      walk_block(s.body)
      pop_scope()
      loop_depth = loop_depth - 1
    elseif k == "GenFor" then
      for _, e in ipairs(s.exprs) do walk_expr(e) end
      loop_depth = loop_depth + 1
      push_scope()
      for _, n in ipairs(s.names) do declare(n.name, n.line, nil) end
      walk_block(s.body)
      pop_scope()
      loop_depth = loop_depth - 1
    elseif k == "Return" then
      for _, e in ipairs(s.exprs) do s.val = s.val or walk_expr(e) end
    end
  end

  function walk_block(stats)
    for _, s in ipairs(stats) do walk_stat(s) end
  end

  function walk_function(f)
    if f.walked then return end
    f.walked = true
    local saved_loop = loop_depth
    loop_depth = 0
    fn_depth = fn_depth + 1
    push_scope()
    for _, p in ipairs(f.params) do declare(p.name, p.line, nil) end
    walk_block(f.body)
    for _, s in ipairs(f.body) do
      if s.k == "Return" and s.exprs[1] then f.ret = s.val end
    end
    pop_scope()
    fn_depth = fn_depth - 1
    loop_depth = saved_loop
  end

  push_scope()
  walk_block(ast)
  local last = ast[#ast]
  pop_scope()

  -- Callbacks: main.lua returns {start=, event=, stop=, suspend=, resume=}.
  local CALLBACKS = {start = true, event = true, stop = true, suspend = true, resume = true}
  if not last or last.k ~= "Return" or #last.exprs == 0 then
    add("error", "lua_return", "main.lua 最后要 return 一张表 {start = function() ... end, event = function(e) ... end, stop = ...}", last and last.line,
        "设备加载后报 \"main.lua must return a table\" 并结束应用")
  else
    local v = last.val
    local node = last.exprs[1]
    if node.k ~= "Table" and node.k ~= "Name" and node.k ~= "Call" and node.k ~= "Paren" then
      add("error", "lua_return", "main.lua 返回的不是表", last.line)
    elseif v and v.tbl then
      local f = v.tbl.fields
      if not f.start then
        add("warning", "lua_no_start", "返回的表里没有 start：应用打开后什么也不画", last.line, "start 里画首屏并 bobo.canvas.commit()")
      end
      if not f.event then
        add("note", "lua_no_event", "返回的表里没有 event：应用收不到点按、按键和计时器", last.line)
      end
      for key in pairs(f) do
        if not CALLBACKS[key] then
          local near = closest(key, {"start", "event", "stop", "suspend", "resume"})
          add("warning", "lua_callback_unknown", ("返回的表里的 %s 不会被系统调用（回调只有 start / event / stop / suspend / resume）"):format(key),
              last.line, near and ("是不是 " .. near .. "？") or "输入、计时器、重绘都从 event(e) 进来，按 e.type 分发")
        end
      end
    end
  end

  -- Globals.
  local wnames = {}
  for name in pairs(gwrites) do wnames[#wnames + 1] = name end
  table.sort(wnames)
  for _, name in ipairs(wnames) do
    summary.globals.written[#summary.globals.written + 1] = name
    if not gdeclared[name] then
      add("warning", "lua_global_leak", ("%s 是全局变量（没有 local）"):format(name), gwrites[name],
          "加 local；跨函数共享的状态放进一张 local 表")
    end
  end
  local rnames = {}
  for name in pairs(greads) do rnames[#rnames + 1] = name end
  table.sort(rnames)
  for _, name in ipairs(rnames) do
    summary.globals.read[#summary.globals.read + 1] = name
    if not gwrites[name] and not gdeclared[name] then
      local r = greads[name]
      local cands = {}
      for _, sc in ipairs({}) do end
      local near = closest(name, wnames)
      if r.called then
        add("error", "lua_undefined_global", ("调用了未定义的 %s（运行到这里报 attempt to call a nil value）"):format(name), r.called,
            near and ("是不是 " .. near .. "？") or "先定义（local function），或检查拼写")
      else
        add("warning", "lua_undefined_global", ("读取了未定义的全局变量 %s（值是 nil）"):format(name), r.line,
            near and ("是不是 " .. near .. "？") or "先用 local 定义，或检查拼写")
      end
    end
  end

  -- Permissions.
  local perm_names = {}
  for p in pairs(uses_perm) do perm_names[#perm_names + 1] = p end
  table.sort(perm_names)
  for _, p in ipairs(perm_names) do
    summary.uses[#summary.uses + 1] = p
    if not declared[p] then
      add("warning", "lua_permission_undeclared", ("用到了需要权限 \"%s\" 的接口，但 app.json 的 permissions 没有它：调用会返回 nil, \"denied\""):format(p),
          uses_perm[p], ("在 app.json 加 \"permissions\": [\"%s\"]"):format(p))
    end
  end
  for p in pairs(declared) do
    if not uses_perm[p] then
      add("note", "lua_permission_unused", ("app.json 声明了权限 \"%s\"，代码没有用到"):format(p), nil, "不用就删掉，用户看到的权限越少越好")
    end
  end

  -- Refresh.
  if not has_commit then
    add("warning", "lua_no_commit", "没有调用 bobo.canvas.commit()：画的东西不会上屏", nil, "画完一屏或一块后 commit（换页可以 mode=\"half\"）")
  end

  -- Budgets.
  if timer_sites > 8 then
    add("note", "lua_budget_timers", ("有 %d 处 bobo.timer.after：同时最多 8 个，确认用完的会到期或被 cancel"):format(timer_sites), nil)
  end
  if #region_in_loop > 0 then
    add("note", "lua_budget_regions", ("在循环里登记命中区域（第 %s 行）：每屏最多 64 个，满了返回 nil, \"limit\""):format(table.concat(region_in_loop, "、")), region_in_loop[1],
        "列表要分页；用 sim.run 看 peaks.regions")
  end

  -- Characters no font of a shipped device draws: the embedded base font and the SD-card system font (every device
  -- has it), i.e. emoji and rare symbols. Chinese text is never reported.
  if have_glyphs then
    -- Strings the app never draws (internal keys, messages it replaces) are marked by the author:
    --   x = "⌫"  -- glyphs-ok: internal key        (a comment containing glyphs-ok skips that line)
    --   -- glyphs-ok: begin ... -- glyphs-ok: end    (skips every line in between)
    local ok_lines, in_block, ln = {}, false, 0
    for l in (source .. "\n"):gmatch("([^\n]*)\n") do
      ln = ln + 1
      local c = l:match("%-%-(.*)$")
      if c and c:find("glyphs-ok", 1, true) then
        if c:match("^%s*glyphs%-ok:%s*begin") then in_block = true
        elseif c:match("^%s*glyphs%-ok:%s*end") then in_block = false end
        ok_lines[ln] = true
      elseif in_block then
        ok_lines[ln] = true
      end
    end
    local missing, where = {}, {}
    for _, s in ipairs(strings) do
      if not ok_lines[s.line] and s.v:find("[\128-\255]") and utf8.len(s.v) then
        for _, cp in utf8.codes(s.v) do
          if cp > 127 and not drawable(cp) and not missing[cp] then
            missing[cp] = true
            where[#where + 1] = {cp = cp, line = s.line}
          end
        end
      end
    end
    if #where > 0 then
      table.sort(where, function(a, b) return a.line < b.line or (a.line == b.line and a.cp < b.cp) end)
      local chars, lines = {}, {}
      for i, w in ipairs(where) do
        if i <= 40 then chars[#chars + 1] = utf8.char(w.cp) end
        if #lines < 6 and lines[#lines] ~= w.line then lines[#lines + 1] = w.line end
      end
      add("warning", "lua_glyph_missing", ("%d 个字连设备的系统字库也没有（画不出来）：%s"):format(#where, table.concat(chars)),
          where[1].line, "多半是 emoji 或少见符号：换成文字，或用 line / fill / rect 画出来（汉字都在系统字库里，不用为字库改字）；"
          .. "确实不会画到屏幕上的串（内部键）在那一行加注释 -- glyphs-ok")
      issues[#issues].lines = json.array(lines)
    end
  end

  local used = {}
  for n in pairs(api_used) do used[#used + 1] = n end
  table.sort(used)
  for _, n in ipairs(used) do summary.api[#summary.api + 1] = n end
  return report()
end

return M
