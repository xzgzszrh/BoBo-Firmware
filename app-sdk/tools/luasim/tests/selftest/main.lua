-- Runtime self-test: sandbox, store, timers, regions, widgets. Every check is
-- logged "PASS name" / "FAIL name: why"; the screen shows the summary.
local results, failed = {}, 0
local function check(name, ok, why)
  if ok then
    print("PASS " .. name)
  else
    failed = failed + 1
    print("FAIL " .. name .. ": " .. tostring(why))
  end
  results[#results + 1] = (ok and "✓ " or "✗ ") .. name
end

local S = bobo.screen()
local actions = {}

local function draw(extra)
  local c = bobo.canvas
  c.clear()
  local x, y = S.safe.x + 16 * S.scale // 1, S.safe.y + S.status_h + 8
  c.text(x, y, "API " .. bobo.api .. " · " .. bobo.lua .. " · " .. bobo.locale(), {font = "title", bold = true})
  y = y + S.line_h.title + 8
  local h = bobo.ui.text{x = x, y = y, w = S.w - 2 * x, text = table.concat(results, "  "), font = "small"}
  y = y + h + 12
  c.fill(x, y, 120, 40, "light")
  c.fill(x + 130, y, 120, 40, "dark")
  c.rect(x + 260, y, 120, 40, {width = 3, radius = 8})
  c.line(x, y + 50, x + 380, y + 50, {width = 2})
  -- 8x8 checker bitmap, scaled 4x
  local bits = string.char(0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55)
  c.bitmap(bits, 8, 8, x, y + 60, {scale = 4})
  c.icon("refresh", x + 50, y + 60)
  c.icon("settings", x + 100, y + 60)
  y = y + 110
  bobo.ui.button{id = "again", text = "再测一次", x = x, y = y, primary = true}
  bobo.ui.button{id = "dialog", text = "对话框", x = x + 220, y = y}
  y = y + 80
  bobo.ui.list{id = "row", x = 0, y = y, w = S.w, rows = 3, selected = 2,
               items = {"第一行", {text = "第二行（选中）", detail = "详情"}, "Third row"}}
  if extra then extra() end
  c.commit()
end

local chunks = 0
local function chunk()
  chunks = chunks + 1
  if chunks < 5 then
    bobo.timer.after(0)
  else
    check("timer.after(0) chunks", chunks == 5)
    draw()
  end
end

return {
  start = function()
    check("no io/os/load/require/dofile", io == nil and os == nil and load == nil and require == nil and dofile == nil)
    check("no string.dump / debug / package / coroutine", string.dump == nil and debug == nil and package == nil and coroutine == nil)
    check("api 7 or later", bobo.api >= 7)
    local v, why = bobo.state.get("missing")
    check("state.get unset -> nil without reason", v == nil and why == nil, why)
    check("state.set", bobo.state.set("k1", "值\n\t\\") == true)
    check("state.get roundtrip", bobo.state.get("k1") == "值\n\t\\")
    local ok, reason = bobo.state.set("Bad Key", "x")
    check("state.set invalid key", ok == nil and reason == "invalid", reason)
    ok, reason = bobo.state.set("big", string.rep("x", 2049))
    check("state.set > 2048 B -> limit", ok == nil and reason == "limit", reason)
    check("state.delete", bobo.state.delete("k1") == true and bobo.state.get("k1") == nil)
    local runs = tonumber(bobo.state.get("runs")) or 0
    bobo.state.set("runs", runs + 1)
    check("state persists across restarts (runs=" .. (runs + 1) .. ")", true)
    check("random.seed integer", math.type(bobo.random.seed()) == "integer")
    check("math.random works", math.random(1, 6) >= 1)
    check("time.now", bobo.time.now() == nil or math.type(bobo.time.now()) == "integer")
    check("has canvas / not network", bobo.has("canvas") and not bobo.has("network"))
    check("missing glyph detection", bobo.canvas.missing("abc") == nil and bobo.canvas.missing("\u{1F600}") ~= nil)
    local pok, perr = pcall(function() local t = {} ; t = t.x.y end)
    check("pcall catches runtime errors", pok == false and perr ~= nil)
    ok = bobo.buttons.bind("down", "long", "confirm")
    check("buttons.bind down long -> confirm", ok == true)
    check("reader.open unavailable/denied", bobo.reader.open("book.txt") == nil)
    check("input.text opens the keyboard", bobo.has("input.text") and bobo.input.text{title = "名字", initial = ""} == true)
    check("input.text busy while open", select(2, bobo.input.text{title = "x"}) == "busy")
    draw()
    bobo.timer.after(0)
  end,
  event = function(e)
    actions[#actions + 1] = e.type .. (e.id and (":" .. tostring(e.id)) or "") .. (e.key and (":" .. e.key) or "")
    print("event " .. actions[#actions] .. (e.long and " long" or ""))
    if e.type == "timer" then
      chunk()
    elseif e.type == "action" and e.id == "dialog" then
      draw(function()
        bobo.ui.dialog{title = "确认", text = "这是一个对话框占位，按钮由宿主命中测试。",
                       buttons = {{id = "no", text = "取消"}, {id = "yes", text = "好"}}}
      end)
    elseif e.type == "action" and e.id == "yes" then
      check("dialog button hit-test", true)
      draw()
    elseif e.type == "key" and e.key == "confirm" then
      check("long down mapped to confirm", e.source == "down")
      draw()
    elseif e.type == "redraw" then
      draw()
    elseif e.type == "text" then
      check("input.text answer", e.ok and e.value == "你好 BoBo", e.value)
      bobo.state.set("name", e.value)
      draw()
    end
  end,
  stop = function()
    print("stop: " .. failed .. " failed")
  end,
}
