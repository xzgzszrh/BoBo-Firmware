-- lua-keys: the API 8 key sample for light apps (app-sdk/docs/API8.md §2).
-- Borrows the logical previous page (up), next page (down) and confirm
-- keys with short, long and double presses, narrows the left-edge back
-- swipe, and shows what this board can lend, what was lent and the last 8 key
-- events. Needs the "buttons" permission (granted on install; 应用信息 ›
-- 权限 can switch it off, and claim then answers nil, "denied").
--
-- The host takes borrowed keys back whenever another screen covers the app
-- (control center, keyboard, sleep) and lends them again when it is back:
-- the app only redraws on the "redraw" event that follows.

local c, ui = bobo.canvas, bobo.ui
local scr = bobo.screen()
local function px(n) return math.floor(n * scr.scale + 0.5) end

local T = {
  zh_CN = {title = "按键实验室", lendable = "本机可借的键", granted = "已借到", events = "最近的按键",
           none = "（无）", claim = "借用按键", release = "释放按键",
           released = "已释放：没借的键照常送达（短按 / 长按）",
           denied = "没借到：按键权限已关闭（应用信息 > 权限）", invalid = "没借到：参数不对",
           unavailable = "没借到：这个固件不支持借键（需要 API 8）",
           hint = "按侧键、确认键，试试短按、长按和双击", keys = "键：", gestures = "手势：",
           short = "短按", long = "长按", double = "双击", lent = "借用", plain = "未借"},
  zh_TW = {title = "按鍵實驗室", lendable = "本機可借的鍵", granted = "已借到", events = "最近的按鍵",
           none = "（無）", claim = "借用按鍵", release = "釋放按鍵",
           released = "已釋放：沒借的鍵照常送達（短按 / 長按）",
           denied = "沒借到：按鍵權限已關閉（應用資訊 > 權限）", invalid = "沒借到：參數不對",
           unavailable = "沒借到：這個韌體不支援借鍵（需要 API 8）",
           hint = "按側鍵、確認鍵，試試短按、長按和雙擊", keys = "鍵：", gestures = "手勢：",
           short = "短按", long = "長按", double = "雙擊", lent = "借用", plain = "未借"},
  en = {title = "Key Lab", lendable = "Keys this board lends", granted = "Lent to this app", events = "Last keys",
        none = "(none)", claim = "Borrow keys", release = "Release keys",
        released = "Released: keys arrive as before (short / long)",
        denied = "Not lent: the keys permission is off (App info > Permissions)", invalid = "Not lent: bad arguments",
        unavailable = "Not lent: this firmware cannot lend keys (needs API 8)",
        hint = "Press the side keys and Confirm: short, long, double", keys = "Keys: ", gestures = "Gestures: ",
        short = "short", long = "long", double = "double", lent = "lent", plain = "not lent"},
}
local S = T[bobo.locale()] or T.en

-- Every key name an app can ask for, in display order.
local ORDER = {"up", "down", "confirm"}

local granted           -- what claim() lent: {keys = {...}, gestures = {...}}, or nil
local status            -- why nothing is lent: "denied", "invalid", "unavailable", "released"
local events = {}       -- the last 8 key events as text, newest first

local function claim()
  if not (bobo.buttons and bobo.buttons.claim) then
    granted, status = nil, "unavailable"
    return
  end
  -- Keys this board does not have, and gestures it keeps for the system
  -- (on the Metalio touch boards Confirm is the AI key: short press only),
  -- are left out of the answer rather than failing the call.
  local lent, why = bobo.buttons.claim{keys = ORDER, gestures = {"short", "long", "double"}, back_edge = "narrow"}
  granted, status = lent, why
end

local function release()
  if bobo.buttons and bobo.buttons.release then bobo.buttons.release() end
  granted, status = nil, "released"
end

local function gesture_list(list)
  local out = {}
  for i, g in ipairs(list or {}) do out[i] = S[g] or g end
  return #out > 0 and table.concat(out, " / ") or S.none
end

local function record(e)
  local gesture = e.gesture or (e.long and "long" or "short")
  local line = string.format("%s · %s · %s", tostring(e.key), S[gesture] or gesture, e.claimed and S.lent or S.plain)
  if e.source then line = line .. " (" .. tostring(e.source) .. ")" end  -- rewritten by buttons.bind
  table.insert(events, 1, line)
  events[9] = nil
end

local function draw(mode)
  c.clear()
  local x, w = scr.safe.x + px(24), scr.safe.w - px(48)
  local y = scr.safe.y + scr.status_h + px(8)
  c.text(x, y, S.title, {font = "title", bold = true})
  y = y + scr.line_h.title + px(12)

  local function heading(text)
    c.text(x, y, text, {font = "body", bold = true})
    y = y + scr.line_h.body + px(6)
  end
  local function row(text)
    local h = ui.text{text = text, x = x + px(12), y = y, w = w - px(12), font = "small"}
    y = y + h + px(4)
  end

  heading(S.lendable)
  local available = bobo.buttons and bobo.buttons.available and bobo.buttons.available() or {}
  local any = false
  for _, k in ipairs(ORDER) do
    if available[k] then
      row(k .. "：" .. gesture_list(available[k]))
      any = true
    end
  end
  if not any then row(S.none) end
  y = y + px(10)

  heading(S.granted)
  if granted then
    local keys = granted.keys or {}
    row(S.keys .. (#keys > 0 and table.concat(keys, ", ") or S.none))
    row(S.gestures .. gesture_list(granted.gestures))
  else
    row(S[status] or tostring(status))
  end
  y = y + px(10)

  heading(S.events)
  if #events == 0 then row(S.hint) end
  for _, line in ipairs(events) do row(line) end

  local bh = scr.line_h.body + px(24)
  local by = scr.safe.y + scr.safe.h - bh - px(16)
  ui.button{id = "toggle", text = granted and S.release or S.claim, x = x, y = by, w = w, h = bh, primary = true}
  c.commit{mode = mode or "fast"}
end

return {
  start = function(ctx)
    -- ctx (API 8) carries ctx.book / ctx.open_ref for reading apps; unused here.
    claim()
    draw("half")
  end,
  event = function(e)
    if e.type == "key" then
      record(e)
      draw()
    elseif e.type == "action" then
      if e.id == "toggle" then
        if granted then release() else claim() end
      end
      draw()
    elseif e.type == "redraw" then
      draw("half")
    end
  end,
  resume = function()
    -- Nothing to do: the host lends the claimed keys again, then sends "redraw".
  end,
  stop = function() end,
}
