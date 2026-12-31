-- Native Paracraft regression. Run this NPL script via run_npl_code in a new
-- disposable superflat world with the default camera and shadows off.
-- Poll return GameLogic.LargeModelCulling.step() until phase == "done".
-- Check passed and the per-view results. Call .close() if cancelling early.
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/SimCity/Mesh/MeshKit.lua")
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/SimCity/Mesh/MeshParaX.lua")
local mesh=commonlib.gettable("MyCompany.Aries.Game.Tasks.SimCity")
if GameLogic.LargeModelCulling then GameLogic.LargeModelCulling.close() end
local scene=ParaScene.GetAttributeObject()
assert(not scene:GetField("SetShadow",false),"Disable shadows for the tile culling test")
local player=GameLogic.GetPlayer()
local x,y,z=player:GetPosition()
assert(math.abs(x-20000)<64 and math.abs(z-20000)<64,"Use a fresh superflat world")
local eye={ParaCamera.GetEyePos()}
local oldLOD=GameLogic.options:IsLODEnabled()
local tag="large_culling_"..ParaGlobal.timeGetTime()
local root="temp/"..tag
local p={objects={},results={},passed=true}
GameLogic.LargeModelCulling=p
function p.close()
    for _,o in ipairs(p.objects) do
        if o:IsValid() then ParaScene.Delete(o) end
    end
    p.objects={}
    GameLogic.options:EnableLOD(oldLOD)
    player:SetPosition(x,y,z)
    ParaCamera.SetEyePos(unpack(eye))
    ParaIO.DeleteFile(root..".x")
    ParaIO.DeleteFile(root..".bmax")
    GameLogic.LargeModelCulling=nil
end

-- A global LiveModel-style ParaX object and a local BMaxObject straddle the
-- x=20000 tile boundary. Their origins are behind the eye when facing +X.
local model=mesh.MeshKit.new()
model:BoxAt({0,.5,0},{144,1,24},"#49c480")
model:BoxAt({0,4,-6},{144,6,1},"#e1a52a")
assert(mesh.MeshParaX.Write(root..".x",model))
local function writeWall(width)
    local blocks={}
    for i=0,width-1 do
        for j=0,6 do blocks[#blocks+1]="{"..i..","..j..",0,10,687,}" end
    end
    local file=ParaIO.open(root..".bmax","w")
    assert(file:IsValid())
    file:WriteString('<pe:blocktemplate auto_scale="false"><pe:blocks>{'..table.concat(blocks,",")..'}</pe:blocks></pe:blocktemplate>')
    file:close()
end
writeWall(144)
local a=ParaAsset.LoadParaX("",root..".x")
local b=ParaAsset.LoadParaX("",root..".bmax")
a:LoadAsset()
b:LoadAsset()
GameLogic.options:EnableLOD(false)
player:SetPosition(20016.5,y,20000.5)

local function frame() return scene:GetField("FrameNumber",-1) end
local start=frame()
local function attach(o)
    o:SetPersistent(false)
    o:SetField("EnablePhysics",false)
    ParaScene.Attach(o)
    p.objects[#p.objects+1]=o
    return o
end
local function character(name,position,scale)
    local o=ParaScene.CreateCharacter(tag..name,a,"",true,.3,0,scale)
    o:SetField("IsControlledExternally",true)
    o:SetPosition(position,y,20000.5)
    return attach(o)
end
local large,wall,small
local function create()
    large=character("_large",19962.5,1)
    wall=ParaScene.CreateObject("BMaxObject",tag.."_wall",19962.5,y,20005.5)
    wall:SetField("assetfile",root..".bmax")
    attach(wall)
    small=character("_small",19990,.04)
end
local views={
    {"initial away",0,true,true,false},
    {"toward",math.pi,true,true,true},
    {"away",0,true,true,false},
    {"hidden",0,false,false,false,function() large:SetVisible(false) wall:SetVisible(false) end},
    {"shown",0,true,true,false,function() large:SetVisible(true) wall:SetVisible(true) end},
    {"shrunk",0,false,false,false,function() large:SetScale(.1) wall:SetScale(.1) end},
    {"global only",0,true,false,false,function() large:SetScale(1) end},
    {"rotated",0,false,false,false,function() large:SetFacing(math.pi/2) end},
    {"local only",0,false,true,false,function() wall:SetScale(1) end},
    {"reload small",math.pi,true,true,true,function() writeWall(12) b:Refresh() b:LoadAsset() end},
    {"small behind",0,false,false,false},
    {"reload large",0,false,true,false,function() writeWall(144) b:Refresh() b:LoadAsset() end},
    {"grown",0,true,true,false,function() large:SetFacing(0) end},
    {"LOD on",0,true,true,false,function() GameLogic.options:EnableLOD(true) end},
    {"moved in",0,true,true,true,function()
        small:SetPosition(20024,y,20000.5)
        ParaScene.Attach(small)
    end},
    {"moved back",0,true,true,false,function()
        small:SetPosition(19990,y,20000.5)
        ParaScene.Attach(small)
        GameLogic.options:EnableLOD(false)
    end},
    {"reattached",0,true,true,false,function() ParaScene.Attach(large) ParaScene.Attach(wall) end},
    {"return",math.pi,true,true,true},
}
local index=0
function p.step()
    if not a:IsLoaded() or not b:IsLoaded() then
        start=frame()
        return {phase="loading",view=index}
    end
    if frame()-start<8 then return {phase="waiting",view=index} end
    if index==0 then
        create()
    else
        local view=views[index]
        local camera=ParaCamera.GetAttributeObject()
        local pos=camera:GetField("Eye position",{})
        local target=camera:GetField("Lookat position",{})
        local dx=target[1]-pos[1]
        local ok=math.abs(pos[1]-20016.5)<.3 and dx*math.cos(view[2])>.05
            and large:IsGlobal() and not wall:IsGlobal() and small:IsGlobal()
        local result={view=view[1],frame=frame(),eyeX=pos[1],dx=dx,drawn={},wallWidth=wall:GetField("width",-1)}
        if view[1]=="reload small" then ok=ok and math.abs(result.wallWidth-12)<.01 end
        if view[1]=="reload large" then ok=ok and math.abs(result.wallWidth-144)<.01 end
        for i,o in ipairs(p.objects) do
            local drawn=o:GetField("FrameNumber",-1)==result.frame
            result.drawn[i]=drawn -- global ParaX, local BMax, small global control
            ok=ok and drawn==view[i+2]
        end
        result.passed=ok
        p.results[index]=result
        p.passed=p.passed and ok
    end
    index=index+1
    local nextView=views[index]
    if not nextView then
        p.close()
        return {phase="done",passed=p.passed,results=p.results}
    end
    if nextView[6] then nextView[6]() end
    ParaCamera.SetEyePos(.1,.07,nextView[2])
    start=frame()
    return {phase=nextView[1]}
end
return {phase="created"}
