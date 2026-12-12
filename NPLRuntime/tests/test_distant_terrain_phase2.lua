-- Native and WebGL2 depth acceptance in disposable DistantPhase1Depth worlds.
-- Load test_distant_terrain_phase1.lua for the camera fixture, then load this file.
-- Install() authors the ridge and foreground. Use Pose(), Marker(), Foreground() and Stats()
-- from run_npl_code. Profile(label,distance,4) records a warm-up and three 60-second laps.
-- Card(k,invert) writes two complementary masks for each half-step k=0,0.5,...,16.
local T = commonlib.gettable("DistantDepthQA")
local function verifyWorld()
    assert(ParaWorld.GetWorldDirectory():find("DistantPhase1Depth",1,true), "expected an isolated terrain depth fixture")
end
local function renderer()
    return ParaTerrain.GetBlockAttributeObject():GetChild("CMultiFrameBlockWorldRenderer")
end
local function fill(x1,y1,z1,x2,y2,z2,id)
    for x=x1,x2 do for z=z1,z2 do for y=y1,y2 do
        ParaTerrain.SetBlockTemplateByIdx(x,y,z,id)
        assert(ParaTerrain.GetBlockTemplateByIdx(x,y,z)==id)
    end end end
end
function T.Pose(nearDist,farDist,x,y,z,yaw,pitch)
    verifyWorld()
    DistantPhaseOneQA.View(nearDist or 64,farDist or 4096,x or 19408,y or 44,z or 19336,yaw or math.pi/2,pitch or 0)
end
function T.Install()
    verifyWorld()
    local names=commonlib.gettable("MyCompany.Aries.Game.block_types").names
    assert(names.Stone and names.Glass and names.Still_Water)
    fill(19390,25,19147,19426,62,19150,names.Stone)
    fill(19406,38,19131,19410,52,19134,assert(names.Gold_Block))
    fill(19386,35,19299,19398,35,19310,names.Stone)
    fill(19387,36,19300,19397,36,19309,names.Still_Water)
    fill(19418,38,19304,19422,49,19304,names.Glass)
    fill(19423,38,19303,19425,40,19305,names.Stone)
    local lamp=names.Torch or names.Glowstone or names.Light
    if lamp then fill(19424,41,19304,19424,41,19304,lamp) end
    GameLogic.RunCommand("/save")
    return {glass=names.Glass,lamp=lamp,gold=names.Gold_Block}
end
function T.Marker(front,id)
    verifyWorld()
    local z=front and 19166 or 19131
    local old=front and 19131 or 19166
    fill(19406,38,old,19410,52,old+3,0)
    fill(19406,38,z,19410,52,z+3,id)
    GameLogic.RunCommand("/save")
end
function T.Stats()
    local r=renderer()
    local stats={world=ParaWorld.GetWorldDirectory(),path=r:GetField("DistantTerrainPath",-1),
        cpu=r:GetField("DistantTerrainCPUms",-1),draws=r:GetField("DistantDraws",-1),
        upload=r:GetField("DistantUploadBytes",-1),gpu=r:GetField("DistantGPUBytes",-1),
        method=ParaTerrain.GetBlockAttributeObject():GetField("BlockRenderMethod",-1),
        far=GameLogic.options:GetSuperRenderDist(),near=GameLogic.options:GetRenderDist()}
    if r:GetField("DistantGPUTiming",false) then
        stats.gpuSample=r:GetField("DistantGPUSample",0)
        stats.terrainGPUms=r:GetField("DistantTerrainGPUms",-1)
        stats.impostorGPUms=r:GetField("DistantImpostorGPUms",-1)
        stats.compositeGPUms=r:GetField("DistantCompositeGPUms",-1)
    end
    return stats
end

-- The original fixed camera route owns movement and writes frame intervals.
-- Sample the far pass on every callback, including 0 ms timer ticks.
function T.Profile(label, dist, cycles)
    verifyWorld()
    local ui=ParaUI.CreateUIObject("container","DistantDepthSamples","_lt",0,0,1,1)
    ui.background="";ui:AttachToRoot()
    local lines={"elapsed_ms,cpu_ms,path,upload_bytes,mesh_bytes,region_bytes,draws"}
    local start=ParaGlobal.timeGetTime()
    local r=renderer()
    ParaUI.Destroy("DistantQAView")
    DistantPhaseOneQA.Route(label,dist,cycles)
    ui:SetScript("onframemove",function()
        lines[#lines+1]=string.format("%d,%.5f,%d,%d,%d,%d,%d",ParaGlobal.timeGetTime()-start,
            r:GetField("DistantTerrainCPUms",-1),r:GetField("DistantTerrainPath",-1),
            r:GetField("DistantUploadBytes",-1),r:GetField("DistantGPUBytes",-1),
            r:GetField("DistantRegionBytes",-1),r:GetField("DistantDraws",-1))
        if not ParaUI.GetUIObject("DistantPhaseOneQARoute"):IsValid() then
            local f=ParaIO.open("temp/distant-detail-"..label..".csv","w")
            assert(f:IsValid());f:WriteString(table.concat(lines,"\n"));f:close()
            ParaUI.Destroy("DistantDepthSamples")
        end
    end)
end

function T.Foreground(show)
    verifyWorld()
    ParaTerrain.SelectBlock(19424,40,19305,show)
    NPL.load("(gl)script/apps/Aries/Creator/Game/Effects/WeatherEffect.lua")
    local weather=commonlib.gettable("MyCompany.Aries.Game.Effects.WeatherEffect")
    weather:SetStrength("snow",show and 5 or 0)
end

-- Deterministic input textures for the GPU ownership card.
local function cardTexture(name, encoded)
    local path = "temp/phase2-"..name..".png"
    if not ParaIO.DoesFileExist(path) then
        local data = ParaMisc.unbase64(encoded)
        local file = ParaIO.open(path,"w")
        assert(file:IsValid())
        file:write(data,#data)
        file:close()
    end
    return ParaAsset.LoadTexture("",path,1)
end

-- Prime once and wait for both input textures to finish asynchronous loading before counting pixels.
-- Exercise the production resolve shader with coincident near/far samples. The two captures invert ownership colors.
function T.Card(k, invert)
    verifyWorld()
    assert(k>=0 and k<=16)
    local effect=ParaAsset.LoadEffectFile("distant_terrain",":IDR_FX_DISTANT_TERRAIN")
    local white=cardTexture("white","iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAAE0lEQVR4nGP8//8/AwwwwVl4OQCWbgMF7ZjH1AAAAABJRU5ErkJggg==")
    local black=cardTexture("black","iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAIAAAAmkwkpAAAADElEQVR4nGNgIB0AAAA0AAF2Xq7DAAAAAElFTkSuQmCC")
    local target=ParaAsset.LoadTexture("_DistantDepthTestCard","_DistantDepthTestCard",0)
    local old=ParaEngine.GetRenderTarget()
    assert(effect:Begin())
    ParaEngine.SetRenderTarget(target)
    ParaEngine.SetVertexDeclaration(0)
    local params=effect:GetParamBlock()
    local size=ParaEngine.GetAttributeObject():GetField("ScreenResolution",{1280,720})
    local function resolve(base)
        assert(effect:BeginPass(2))
        params:SetTextureObj(0,base and (invert and white or black) or (invert and black or white))
        params:SetTextureObj(1,white);params:SetTextureObj(2,white)
        params:SetVector4("sampleParams",size[1],size[2],0,base and 0 or 1)
        params:SetVector4("projectionZ",0,0,0,1)
        params:SetVector4("handoff",1+k/16,1,0.25,1)
        effect:CommitChanges();ParaEngine.DrawQuad();effect:EndPass()
    end
    resolve(true);resolve(false)
    for i=0,2 do effect:SetTexture(i,"") end
    effect:End()
    if old and old:IsValid() then ParaEngine.SetRenderTarget(old) else ParaEngine.SetRenderTarget(0,"") end
    local file=string.format("temp/depth-card-%02d-%d.png",2*k,invert and 1 or 0)
    target:SaveTextureToPNG(file,0,0)
    return file
end
