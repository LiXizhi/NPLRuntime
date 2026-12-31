-- Native Paracraft regression. Run this entire NPL script once via run_npl_code
-- in a stationary loaded world. After each load, call return GameLogic.BoundsProbe.step()
-- until it reports "done". Call GameLogic.BoundsProbe.close() if cancelling early.
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/SimCity/Mesh/MeshKit.lua")
NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/SimCity/Mesh/MeshParaX.lua")
local mesh=MyCompany.Aries.Game.Tasks.SimCity
if GameLogic.BoundsProbe then GameLogic.BoundsProbe.close() end
local p={objects={},phase=1}
GameLogic.BoundsProbe=p
local tag="bounds_"..ParaGlobal.timeGetTime()
local root="temp/"..tag
local x,y,z=GameLogic.GetPlayer():GetPosition()
local function outside()
    for _,dx in ipairs({25,-25}) do
        for _,dz in ipairs({25,-25}) do
            local screen={}
            ParaScene.GetScreenPosFrom3DPoint(x+dx,y+9,z+dz,screen)
            if not screen.visible then return x+dx,y+9,z+dz end
        end
    end
    error("No offscreen probe location")
end
local u,v,w=outside()
local function writeBMax(n)
    local blocks={}
    for i=1,n do blocks[i]="{0,0,"..i..",10,0,}" end
    local f=ParaIO.open(root..".bmax","w")
    assert(f:IsValid())
    f:WriteString('<pe:blocktemplate auto_scale="false"><pe:blocks>{'..table.concat(blocks,",")..'}</pe:blocks></pe:blocktemplate>')
    f:close()
end
local model=mesh.MeshKit.new()
model:BoxAt({0,.5,0},{2,1,16},"#49c480")
assert(mesh.MeshParaX.Write(root..".x",model))
writeBMax(12)
local a=ParaAsset.LoadParaX("",root..".x")
local b=ParaAsset.LoadParaX("",root..".bmax")
local function add(asset)
    local obj=ParaScene.CreateCharacter(tag.."_"..#p.objects,asset,"",true,.3,0,1)
    obj:SetPersistent(false)
    obj:SetField("EnablePhysics",false)
    obj:SetField("IsControlledExternally",true)
    obj:SetPosition(u,v,w)
    ParaScene.Attach(obj)
    p.objects[#p.objects+1]=obj
    return obj
end
function p.close()
    for _,o in ipairs(p.objects) do
        if o:IsValid() then ParaScene.Delete(o) end
    end
    p.objects={}
    GameLogic.BoundsProbe=nil
end
local one,two,three,four=add(a),add(a),add(b),add(b)
local rotated,swapped=add(a),add(a)
rotated:SetScale(1.5)
rotated:SetFacing(math.pi/2)
swapped:SetField("assetfile",root..".bmax")
local removed=add(b)
ParaScene.Delete(removed)
local function extent(o)
    return {o:GetField("width",0),o:GetField("height",0),o:GetField("depth",0)}
end
local function check(o,dims)
    local actual=extent(o)
    for k=1,3 do
        assert(math.abs(actual[k]-dims[k])<.003,"dimension "..k.." expected "..dims[k].." got "..actual[k])
    end
end
p.inspect=function() return {extent(one),extent(two),extent(three),extent(four),extent(rotated),extent(swapped)} end
function p.step()
    local screen={}
    ParaScene.GetScreenPosFrom3DPoint(u,v,w,screen)
    assert(not screen.visible,"camera moved during probe")
    if not a:IsLoaded() or not b:IsLoaded() then return "loading" end
    local box=b:GetBoundingBox({})
    local size={box.max_x-box.min_x,box.max_y-box.min_y,box.max_z-box.min_z}
    assert(size[1]>0 and size[2]>0 and size[3]>size[1]*3)
    check(one,{2,1,16})
    check(two,{2,1,16})
    check(rotated,{24,1.5,3})
    check(three,size)
    check(four,size)
    check(swapped,size)
    if p.phase==1 then
        p.phase=2
        p.initial=size
        p.warm=add(a)
        writeBMax(6)
        b:Refresh()
        b:LoadAsset()
        return {phase="reload",initial=size}
    end
    check(p.warm,{2,1,16})
    assert(math.abs(size[3]*2-p.initial[3])<.003,"reload did not resize BMax")
    local result={phase="done",initial=p.initial,reloaded=size,instances=p.inspect()}
    p.close()
    return result
end
return {phase="created",instances=p.inspect()}
