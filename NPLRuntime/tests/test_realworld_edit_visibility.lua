-- Run as NPL in the disposable LakeVillage fixture from Tasks/RealWorld/test.
-- Stand at /goto 19199 12 19181, call Lake.View(), enable /realworld on and
-- wait for streaming to finish. Keep the camera still and poll Lake.editResult.
local game = MyCompany.Aries.Game
local lake = game.Tasks.RealWorld.Lake
local blocks = game.BlockEngine
local world = game.GameLogic.GetWorldDirectory()
local attr = ParaTerrain.GetBlockAttributeObject()
assert(not game.GameLogic.isRemote and world:match("RealWorldLakeQA%d+[/\\]?$"))
assert(not lake.running and attr:GetField("RealWorldMode", 0) > 0)
assert(attr:GetField("RealWorldPending", -1) == 0)
local initial = attr:GetField("RealWorldFaces", 0)
assert(initial > 0)
for x = 19199, 19200 do assert(blocks:GetBlockId(x, 12, 19212) == 0) end

local ui = ParaUI.CreateUIObject("container", "RealWorldEditVisibility", "_lt", 0, 0, 1, 1)
ui.background = ""
ui:AttachToRoot()
lake.running, lake.editResult = true, nil
local frame, drops, peak = 0, 0, initial
ui:SetScript("onframemove", function()
    if game.GameLogic.GetWorldDirectory() ~= world then
        ParaUI.Destroy("RealWorldEditVisibility")
        lake.running, lake.editResult = false, {ok=false, error="world changed"}
        return
    end
    local faces = attr:GetField("RealWorldFaces", -1)
    -- These two blocks add faces across a section boundary. Neither section
    -- should vanish while the worker is tessellating its replacement.
    if faces < initial then drops = drops + 1 end
    peak = math.max(peak, faces)
    if frame >= 30 and frame < 390 and frame % 6 == 0 then
        local id = frame % 12 == 6 and 62 or 0
        for x = 19199, 19200 do blocks:SetBlock(x, 12, 19212, id, 0, 0) end
    elseif frame == 450 then
        ParaUI.Destroy("RealWorldEditVisibility")
        lake.running = false
        lake.editResult = {
            ok = drops == 0 and peak > initial and faces == initial,
            initial = initial, peak = peak, final = faces, drops = drops, frames = frame + 1,
        }
    end
    frame = frame + 1
end)
return true
