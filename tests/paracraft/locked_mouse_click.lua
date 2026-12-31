-- Windows native regression. Run via run_npl_code in project 530, third person.
-- Click once while locked, then run GameLogic.LockedClick.simulate().
-- On the next frame run GameLogic.LockedClick.unlock() and click the center.
-- Read return GameLogic.LockedClick.finish() or call .close() to cancel.
NPL.load("(gl)script/ide/System/Windows/Screen.lua")
local Screen = commonlib.gettable("System.Windows.Screen")
if GameLogic.LockedClick then GameLogic.LockedClick.close() end
assert(not ParaUI.IsMouseLocked(), "Start with the mouse unlocked")
local root = ParaUI.GetUIObject("root")
local cx, cy = math.floor(root.width / 2), math.floor(root.height / 2)
local x = math.floor(root.width / 4)
local test = {events = {}, phase = "locked"}
GameLogic.LockedClick = test
local panel = ParaUI.CreateUIObject("container", "LockedClickProbe", "_fi", 0, 0, 0, 0)
panel.background = ""
panel.zorder = 10000
panel:AttachToRoot()

local function target(name, label, px)
    local button = ParaUI.CreateUIObject("container", name, "_lt", px - 72, cy - 40, 144, 80)
    button.background = "Texture/whitedot.png"
    _guihelper.SetUIColor(button, "#f4f8ff")
    panel:AddChild(button)
    local text = ParaUI.CreateUIObject("text", "label", "_ct", -55, -10, 110, 24)
    text.enabled = false
    text.text = label
    text:GetFont("text").color = "16 32 56"
    button:AddChild(text)
    local function record(action)
        table.insert(test.events, {phase = test.phase, target = name, action = action,
            button = mouse_button, x = mouse_x, y = mouse_y})
        _guihelper.SetUIColor(button, "#80e6ad")
    end
    button:SetScript("onmousedown", function() record("down") end)
    button:SetScript("onmouseup", function() record("up") end)
end
target("Crosshair", L"准星位置", x)
target("Center", L"窗口中心", cx)
function test.simulate()
    test.phase = "simulated"
    local sx, sy = Screen:GetUIScale(true)
    -- Queue both events before dispatch to exercise per-event input origin.
    root:SetField("SendMouseButtonEvent", {cx * sx, cy * sy, 0, 0})
    root:SetField("SendMouseButtonEvent", {cx * sx, cy * sy, 0, 1})
end
function test.unlock()
    ParaUI.LockMouse(false)
    test.phase = "unlocked"
end
function test.close()
    test.unlock()
    test.timeout:Change()
    ParaUI.Destroy(panel.id)
    GameLogic.LockedClick = nil
end
function test.finish()
    local seen, passed = {}, true
    for _, e in ipairs(test.events) do
        local locked = e.phase == "locked"
        if e.target ~= (locked and "Crosshair" or "Center")
            or math.abs(e.x - (locked and x or cx)) > 1 or math.abs(e.y - cy) > 1 then
            passed = false
        end
        seen[e.phase .. e.action] = true
    end
    for _, phase in ipairs({"locked", "simulated", "unlocked"}) do
        if not seen[phase .. "down"] or not seen[phase .. "up"] then passed = false end
    end
    test.close()
    return {passed = passed, events = test.events}
end
test.timeout = commonlib.Timer:new({callbackFunc = test.close})
test.timeout:Change(60000)
ParaUI.LockMouse(true)
ParaUI.SetMousePosition(x, cy)
return {crosshair = x, center = cx, y = cy}
