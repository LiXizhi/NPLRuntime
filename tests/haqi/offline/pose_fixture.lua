-- Render the dressed town avatar at an explicit animation frame.
local scene = ParaScene.GetMiniSceneGraph("pose_review_avatar")
scene:SetRenderTargetSize(320, 320)
scene:Reset()
scene:EnableCamera(true)
scene:EnableActiveRendering(true)
scene:SetBackGroundColor("34 46 61 255")
local sceneAttr = scene:GetAttributeObject()
sceneAttr:SetField("ShowSky", false)
sceneAttr:SetField("EnableFog", false)
sceneAttr:SetField("EnableLight", false)
sceneAttr:SetField("EnableSunLight", false)
scene:CameraSetLookAtPos(0, 0.65, 0)
scene:CameraSetEyePosByAngle(1.57, 0.10, 4.0)

local asset = ParaAsset.LoadParaX("", "character/v3/Elf/Female/ElfFemale.xml")
local figure = ParaScene.CreateCharacter("pose_review_figure", asset, "", true, 0.35, 3.2, 1)
figure:SetPosition(0, 0, 0)
scene:AddChild(figure)
local character = figure:ToCharacter()
character:SetBodyParams(1, 1, 0, 1, 1)
character:SetCharacterSlot(12, 1027)
character:SetCharacterSlot(13, 1029)
character:SetCharacterSlot(14, 1031)
character:SetCharacterSlot(16, 1032)

local panel = ParaUI.CreateUIObject("container", "pose_review_panel", "_lt", 0, 0, 320, 320)
panel.zorder = 10000
panel:SetBGImage(scene:GetTexture())
panel:AttachToRoot()

local attr = figure:GetAttributeObject()
local requestPath = "temp/pose-request.txt"
local timer = commonlib.Timer:new({callbackFunc = function()
    if not ParaIO.DoesFileExist(requestPath) then return end
    local file = ParaIO.open(requestPath, "r")
    if not file:IsValid() then return end
    local request = file:GetText()
    file:close()
    ParaIO.DeleteFile(requestPath)
    if request == "town" then
        panel.visible = false
        scene:EnableActiveRendering(false)
        local function freezeActor(actor, name)
            assert(actor and actor:IsValid(), "Missing town actor " .. name)
            local properties = actor:GetAttributeObject()
            properties:SetField("EnableAnim", false)
            properties:SetField("UseGlobalTime", false)
            properties:SetField("IsAnimPaused", true)
            actor:ToCharacter():PlayAnimation(0)
            properties:SetField("AnimFrame", 150)
            local id, frame = properties:GetField("AnimID", -1), properties:GetField("AnimFrame", -1)
            assert(id == 0 and frame == 150, string.format("%s reported pose %d %d", name, id, frame))
        end
        for i = 1, 36 do
            local name = "haqi_guest_" .. i
            freezeActor(ParaScene.GetObject(name), name)
        end
        freezeActor(ParaScene.GetPlayer(), "player")
        ParaScene.SetTimeOfDaySTD(0)
        ParaScene.PauseScene(true)
        local ex, ey, ez = ParaCamera.GetPosition()
        local lx, ly, lz = ParaCamera.GetLookAtPosition()
        local result = ParaIO.open("temp/pose-result.txt", "w")
        result:WriteString(string.format("town 36 %.2f %.2f %.2f %.2f %.2f %.2f", ex, ey, ez, lx, ly, lz))
        result:close()
        return
    end
    local sequence, anim, frame = request:match("^(%d+) (%d+) (%d+)$")
    assert(sequence and anim and frame)
    attr:SetField("EnableAnim", false)
    attr:SetField("UseGlobalTime", false)
    attr:SetField("IsAnimPaused", true)
    character:PlayAnimation(tonumber(anim))
    attr:SetField("AnimFrame", tonumber(frame))
    scene:EnableActiveRendering(false)
    scene:Draw(0)
    scene:SaveToFile("temp/pose-review.png", 320)
    local result = ParaIO.open("temp/pose-result.txt", "w")
    result:WriteString(string.format("%s %d %d", sequence,
        attr:GetField("AnimID", -1), attr:GetField("AnimFrame", -1)))
    result:close()
end})
timer:Change(0, 100)
