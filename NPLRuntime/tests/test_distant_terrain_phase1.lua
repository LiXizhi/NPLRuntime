-- Native NPL regression route in a disposable world named DistantPhase1.
local T = commonlib.gettable("DistantPhaseOneQA")
local function checkWorld()
    assert(ParaWorld.GetWorldDirectory():find("DistantPhase1",1,true), "expected disposable DistantPhase1 world")
end
function T.Fixture()
    checkWorld()
    local blocks=commonlib.gettable("MyCompany.Aries.Game.block_types").names
    local n=0
    local function fill(x0,y0,z0,x1,y1,z1,id)
        for x=x0,x1 do for z=z0,z1 do for y=y0,y1 do
            ParaTerrain.SetBlockTemplateByIdx(x,y,z,id)
            assert(ParaTerrain.GetBlockTemplateByIdx(x,y,z)==id,"fixture cell unavailable")
            n=n+1
        end end end
    end
    fill(19400,16,19184,19504,16,19208,blocks.Stone)
    fill(19402,17,19185,19502,17,19207,blocks.Still_Water)
    fill(19405,18,19191,19408,44,19194,blocks.Stone)
    fill(19495,18,19191,19498,44,19194,blocks.Stone)
    fill(19405,45,19190,19498,46,19195,blocks.Stone)
    fill(19457,47,19192,19458,100,19193,blocks.Stone)
    -- A cap crossing the Y section boundary must not light the bridge or
    -- replace either of the two lower physical layers in the PLD2 sample.
    for _,x in ipairs({19450,19462}) do
        fill(x,47,19194,x+1,63,19194,blocks.Stone)
        fill(x,64,19194,x,x==19450 and 64 or 65,19194,blocks.Glowstone)
    end
    -- The roof and facade share a template but have distinct RGB444 data.
    fill(19466,47,19194,19466,61,19194,blocks.ColorBlock)
    for y=47,61 do
        ParaTerrain.SetBlockUserDataByIdx(19466,y,19194,y>=60 and 0xb64 or 0xeed)
    end
    fill(19442,86,19214,19471,90,19236,blocks.Stone)
    fill(19432,18,19163,19483,53,19169,blocks.Stone)
    GameLogic.RunCommand("/save")
    return n
end
function T.Route(label,dist,cycles)
    checkWorld()
    local ui=ParaUI.GetUIObject("DistantPhaseOneQARoute")
    if ui:IsValid() then ParaUI.Destroy("DistantPhaseOneQARoute") end
    local block=commonlib.gettable("MyCompany.Aries.Game.BlockEngine")
    local opt=GameLogic.options
    opt:SetRenderDist(64,false)
    opt:SetSuperRenderDist(dist,false)
    local p=ParaScene.GetPlayer()
    local cam=ParaCamera.GetAttributeObject()
    local r=ParaTerrain.GetBlockAttributeObject():GetChild("CMultiFrameBlockWorldRenderer")
    ParaEngine.GetAttributeObject():SetField("RefreshTimer",0)
    local lines={"run,seconds,frame_ms,upload_bytes,gpu_bytes,region_bytes,draws"}
    ParaScene.GetPlayer():SetVisible(false)
    local last,start,run=nil,nil,1
    local out="temp/distant-"..label..".csv"
    ui=ParaUI.CreateUIObject("container","DistantPhaseOneQARoute","_lt",0,0,1,1)
    ui.background="";ui:AttachToRoot()
    ui:SetScript("onframemove",function()
        local now=ParaGlobal.timeGetTime()
        if not start then start=now; last=now end
        local t=(now-start)/1000
        local a=t*math.pi/15
        local x=t<40 and 19456+math.sin(a)*94 or 19140+math.sin(a)*55
        local z=19320+math.cos(a)*40
        local wx,wy,wz=block:real(x,62+math.cos(a)*15,z)
        p:SetPosition(wx,wy,wz)
        cam:SetField("CameraObjectDistance",0.1)
        cam:SetField("CameraLiftupAngle",0.04)
        cam:SetField("CameraRotY",a)
        if now>last then
            lines[#lines+1]=string.format("%d,%.3f,%d,%d,%d,%d,%d",run,t,now-last,
                r:GetField("DistantUploadBytes",-1),r:GetField("DistantGPUBytes",-1),
                r:GetField("DistantRegionBytes",-1),r:GetField("DistantDraws",-1))
        end
        last=now
        if t>=60 then
            local f=ParaIO.open(out,"w");assert(f:IsValid());f:WriteString(table.concat(lines,"\n"));f:close()
            if run>=cycles then ParaUI.Destroy("DistantPhaseOneQARoute"); return end
            run=run+1; start=nil
        end
    end)
    return out
end


function T.View(near,far,x,y,z,yaw,pitch)
    checkWorld()
    ParaUI.Destroy("DistantQAView")
    local b=commonlib.gettable("MyCompany.Aries.Game.BlockEngine")
    local c=ParaCamera.GetAttributeObject()
    local wx,wy,wz=b:real(x or 19456,y or 53,z or 19322)
    GameLogic.options:SetRenderDist(near,false)
    GameLogic.options:SetSuperRenderDist(far,false)
    local p=ParaScene.GetPlayer()
    p:SetVisible(false)
    local function pose()
        p:SetPosition(wx,wy,wz)
        c:SetField("CameraObjectDistance",0.1)
        c:SetField("CameraRotY",yaw or math.pi/2)
        c:SetField("CameraLiftupAngle",pitch or 0.04)
    end
    local ui=ParaUI.CreateUIObject("container","DistantQAView","_lt",0,0,1,1)
    ui.background="";ui:AttachToRoot();ui:SetScript("onframemove",pose);pose()
end
function T.Stats()
    local r=ParaTerrain.GetBlockAttributeObject():GetChild("CMultiFrameBlockWorldRenderer")
    local result={world=ParaWorld.GetWorldDirectory(),near=GameLogic.options:GetRenderDist(),
        far=GameLogic.options:GetSuperRenderDist(),distance=r:GetField("RenderDistance",-1),
        finished=r:GetField("IsFinished",false), enabled=r:GetField("Enabled",false)}
    for _,name in ipairs({"UploadBytes","GPUBytes","RegionBytes","Draws","CompletedRegions","LegacyRegions",
        "RenderFileReads","RenderInflates","WorkerFileReads","WorkerInflates","WorkerDeflates"}) do
        result[name]=r:GetField("Distant"..name,-1)
    end
    return result
end


-- Force a shared 12 KiB upload allowance while entering a new camera quadrant.
function T.SmallUploadBudget()
    checkWorld()
    local block=ParaTerrain.GetBlockAttributeObject()
    local builder=block:GetChild("ChunkVertexBuilderManager")
    local renderer=block:GetChild("CMultiFrameBlockWorldRenderer")
    local prior=builder:GetField("MaxBytesToUploadPerTick",-1)
    assert(prior>0)
    local limit=12288
    builder:SetField("MaxBytesToUploadPerTick",limit)
    local probe=ParaUI.CreateUIObject("container","DistantQAUploadProbe","_lt",0,0,1,1)
    probe.background="";probe:AttachToRoot()
    local start=ParaGlobal.timeGetTime()
    local frames,peak,total=0,0,0
    T.uploadProbe=nil
    probe:SetScript("onframemove",function()
        local bytes=renderer:GetField("DistantUploadBytes",0)
        frames=frames+1;peak=math.max(peak,bytes);total=total+bytes
        if ParaGlobal.timeGetTime()-start>=3000 then
            builder:SetField("MaxBytesToUploadPerTick",prior)
            T.uploadProbe={frames=frames,peak=peak,bytes=total,limit=limit}
            ParaUI.Destroy("DistantQAUploadProbe")
        end
    end)
    T.View(64,2048,19366,57,19295,0.85,0.02)
end
