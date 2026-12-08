local K = kit
local Main = {title = "点选清单"}
local labels, done = {"读书", "休息"}, {}
local has_confirm = false

local function contains(names, target)
  for _, name in ipairs(names or {}) do if name == target then return true end end
  return false
end

-- API 8 only. The board's offer, the user's permission and the actual loan are different.
local function borrow_confirm()
  if not bobo.has("buttons.claim") then return false end
  local offer = bobo.buttons.available()
  if not contains(offer.confirm, "short") then return false end
  local lent = bobo.buttons.claim{keys = {"confirm"}, gestures = {"short"}}
  return lent ~= nil and contains(lent.keys, "confirm")
end

Main.draw = function()
  local y = K.top
  for i, label in ipairs(labels) do
    K.row{x = K.cx, y = y, w = K.cw, h = K.row_h, id = "item", idx = i,
      text = label, detail = done[i] and "已完成" or "未完成", on = function()
        done[i] = not done[i]
        K.save("items", done)
        K.render()
      end}
    y = y + K.row_h
  end
  K.label(K.cx, y, K.cw, K.row_h, has_confirm and "点选，或选中后按确定" or "直接点选", "small")
end

return {
  start = function()
    has_confirm = borrow_confirm()
    done = K.load("items") or {}
    K.open({Main})
  end,
  event = function(e) K.event(e) end,
  stop = function() if has_confirm then bobo.buttons.release() end end,
}
