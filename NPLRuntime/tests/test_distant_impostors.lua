-- Acceptance fixture for an isolated copy of the phase-two ridge world.
-- Use a world name containing DepthImpostors. Load the phase-one and phase-two
-- camera fixtures, then call Load(), Calibrate(true), Write(4000) or Write(10000).
-- Use Measure() for timed samples, Sweep() for a fixed frame count, and Replay() to test disk residency.
local T=commonlib.gettable("DistantImpostorQA");
local G=commonlib.gettable("MyCompany.Aries.Game");
local W,M=G.DistantImpostorWorld,G.DistantImpostorManifest;
local Region=G.EntityManager.RegionContainer;
local function world()
    local dir=ParaWorld.GetWorldDirectory();
    assert(dir:find("DepthImpostors",1,true),"use an isolated impostor QA world");
    return dir;
end
local function renderer() return ParaTerrain.GetBlockAttributeObject():GetChild("CMultiFrameBlockWorldRenderer") end
local function path(x,z)
    return format("%sblockWorld.lastsave/%d_%d.region.xml",world(),x,z);
end
local function model(name,bx,by,bz,scale)
    return {name="entity",attr={class="EntityBlockModel",item_id=254,bx=bx,by=by,bz=bz,scale=scale or 1,filename="blocktemplates/Pimp"..name..".bmax"}};
end
local names={"regions","assets","visible","draws","views","baked","hits","pool","upload","quality","changes","effective","cards","meshes"};
local function readStats(r,result)
    local i=0;
    for n in r:GetField("DistantImpostorStats",""):gmatch("%d+") do
        i=i+1;
        if not names[i] then break end
        result[names[i]]=tonumber(n);
    end
    for j=i+1,#names do result[names[j]]=nil end
end
function T.State()
    local result={};
    readStats(renderer(),result);
    result.terrain=DistantDepthQA.Stats();result.distribution=W.Stats();
    return result;
end
local function createModel(name,cells)
    local dest=world().."blocktemplates/Pimp"..name..".bmax";
    if ParaIO.DoesAssetFileExist(dest,true) then return end
    assert(not GameLogic.IsReadOnly() and not GameLogic.IsRemoteWorld());
    ParaIO.CreateDirectory(dest);
    local f=ParaIO.open(dest,"w");
    assert(f:IsValid());
    f:WriteString('<pe:blocktemplate auto_scale="false"><pe:blocks>{'..table.concat(cells,",")..'}</pe:blocks></pe:blocktemplate>');
    f:close();
end
function T.Load()
    local tree,tower={}, {};
    for x=-2,2 do for y=0,8 do for z=-2,2 do
        local leaf=y>=4 and x*x+z*z<=9-math.abs(y-6)*2;
        if leaf or (x==0 and z==0 and y<6) then
            tree[#tree+1]=format("{%d,%d,%d,%d,0}",x,y,z,leaf and 137 or 139);
        end
    end end end
    for x=0,6 do for y=0,11 do for z=0,1 do
        local arm=y==10 and z==0;
        if x<3 or arm then tower[#tower+1]=format("{%d,%d,%d,%d,0}",x,y,z,arm and 142 or 23) end
    end end end
    createModel("TreeStatic",tree);createModel("Tower",tower);createModel("Glass",{"{0,0,0,95,0}"});
    for _,key in ipairs({"TreeStatic","Tower","Glass"}) do
        local a=ParaAsset.LoadParaX("",world().."blocktemplates/Pimp"..key..".bmax");a:LoadAsset();
    end
end
function T.AssetInfo()
    local out={};
    for _,key in ipairs({"TreeStatic","Tower","Glass"}) do
        local a=ParaAsset.LoadParaX("",world().."blocktemplates/Pimp"..key..".bmax");
        local m=a:GetAttributeObject():GetChildAt(0);
        out[key]={loaded=a:IsLoaded(),valid=m:IsValid(),static=m:GetField("DistantStaticBMax",false),bounds=a:GetBoundingBox({})};
    end
    return out;
end
function T.Write(n,rx,rz)
    rx,rz=rx or 37,rz or 37;
    local root={name="entities",attr={file_version="0.1"}};
    for j=0,n-1 do
        local x,z=rx*512+412+(j%100),rz*512+130+math.floor(j/100);
        root[#root+1]=model(j%7==0 and "Tower" or "TreeStatic",x,62,z,.5);
    end
    local region=Region:new():init(rx,rz);
    assert(region:SaveXMLDataToFile(root,path(rx,rz)));
    local xml=M.Read(path(rx,rz),16*1024*1024);
    local data=M.Read(path(rx,rz):gsub("%.xml$",".imp"),8*1024*1024);
    local m=assert(M.Decode(data,M.Signature(xml)),"invalid saved PIMP");
    assert(#m.rows==n);
    local sum=20;for _,a in ipairs(m.assets) do sum=sum+34+#a.path end
    assert(#data-sum==32*n);
    if n==4000 then
        local bounds={};
        for id,a in ipairs(m.assets) do
            bounds[id]=ParaAsset.LoadParaX("",world()..a.path):GetBoundingBox({});
        end
        for i,r in ipairs(m.rows) do
            local a=root[i].attr;
            local box=bounds[r[5]+1];
            local x,y,z=G.BlockEngine:real_bottom(a.bx,a.by,a.bz);
            local size=a.scale;
            assert(m.assets[r[5]+1].path==a.filename and r[6]==0 and r[7]==50 and r[8]==4294967295);
            assert(math.abs(r[1]-x-(box.min_x+box.max_x)*size/2)<.003);
            assert(math.abs(r[2]-y-(box.min_y+box.max_y)*size/2)<.003);
            assert(math.abs(r[3]-z-(box.min_z+box.max_z)*size/2)<.003);
            local radius=math.sqrt((box.max_x-box.min_x)^2+(box.max_y-box.min_y)^2+(box.max_z-box.min_z)^2)*size/2;
            assert(math.abs(r[4]-radius)<.001);
            local row=string.pack("<ffffSSSSII",r[1],r[2],r[3],r[4],r[5],r[6],r[7],0,r[8],0);
            assert(data:sub(sum+32*(i-1)+1,sum+32*i)==row);
        end
    end
    assert(not M.Decode(data:sub(1,-2)) and not M.Decode("PIMP"..string.char(2)..data:sub(6)) and not M.Decode(data,"12345678"));
    return {count=#m.rows,records=#data-sum,bytes=#data,assets=#m.assets,signature=ParaMisc.md5(xml)};
end
function T.Calibrate(attach)
    local root={name="entities",attr={file_version="0.1"}};
    for j=0,6 do root[#root+1]=model("TreeStatic",19383+j*8,54,19186,1) end
    local tower=model("Tower",19403,54,19185,1.6);tower.attr.facing=.74;tower.attr.offsetX=1.25;tower.attr.tintColor=4294934528;
    root[#root+1]=tower;
    for index,kv in ipairs({{"pitch",.5},{"roll",.2},{"opacity",.6},{"idleAnim",1},{"bIsAutoTurning",true}}) do
        local node=model("Tower",19382+index*6,44,19165);node.attr[kv[1]]=kv[2];root[#root+1]=node;
    end
    root[#root+1]=model("Glass",19416,44,19165);
    assert(Region:new():init(37,37):SaveXMLDataToFile(root,path(37,37)));
    local m=assert(M.Decode(M.Read(path(37,37):gsub("%.xml$",".imp"),1024*1024)));
    assert(#m.rows==8 and #m.assets==2,"model eligibility: "..#m.rows);
    local r=m.rows[8];assert(r[7]==160 and r[8]==4294934528);
    if attach then
        for _,node in ipairs(root) do
            local a=node.attr;
            ParaTerrain.SetBlockTemplateByIdx(a.bx,a.by,a.bz,254);
            local old=G.EntityManager.GetBlockEntity(a.bx,a.by,a.bz);
            if old then old:Destroy() end
            local entity=assert(G.EntityManager.EntityBlockModel:Create({},node));
            entity:Attach();
        end
    end
    return {eligible=#m.rows,rejected=#root-#m.rows,tower=r};
end
-- Release the region's last asset references, then use its saved manifest again.
function T.Replay()
    local dir=world();
    local m=assert(M.Decode(M.Read(path(37,37):gsub("%.xml$",".imp"),8*1024*1024),nil,ParaTerrain.PublishDistantImpostorRegion~=nil));
    local message,records=M.NativeMessage(m,37,37,dir);
    assert(message);
    renderer():SetField("DistantImpostorRegion","37 37 0 0");
    if records then assert(ParaTerrain.PublishDistantImpostorRegion(message,records))
    else renderer():SetField("DistantImpostorRegion",message) end
end

-- Exercise the length-aware NPL binding and confirm rejected packets leave the region intact.
function T.CheckPackedRegion()
    local dir=world();
    local bytes=assert(M.Read(path(37,37):gsub("%.xml$",".imp"),8*1024*1024));
    local manifest=assert(M.Decode(bytes,nil,true));
    local header,records=M.NativeMessage(manifest,63,63,dir);
    assert(header and manifest.count>0 and #records==manifest.count*32);
    local send=ParaTerrain.PublishDistantImpostorRegion;
    local regions=T.State().regions;
    assert(send(header,records) and T.State().regions==regions+1);
    assert(not send(header,records:sub(2)) and not send(header,records.."x"));
    for _,field in ipairs({{17,"\255\255"},{21,"\0\0"},{23,"\1"},{29,"\1"}}) do
        local offset,value=field[1],field[2];
        local bad=records:sub(1,offset-1)..value..records:sub(offset+#value);
        assert(not send(header,bad));
    end
    assert(T.State().regions==regions+1);
    assert(send("63 63 0 0","") and T.State().regions==regions);
    return manifest.count;
end

-- Run at the settled ridge pose. Change one tint, then exceed both the
-- per-frame upload budget and the stream capacity. No region files are saved.
function T.CheckInstanceStream()
    local dir=world();
    local send=assert(ParaTerrain.PublishDistantImpostorRegion);
    local s=T.State();
    assert(s.regions==1 and s.cards==10000 and s.draws==2 and s.upload==0,"expected the warm ridge pose");
    local bytes=assert(M.Read(path(37,37):gsub("%.xml$",".imp"),8*1024*1024));
    local manifest=assert(M.Decode(bytes,nil,true));
    local header,records=M.NativeMessage(manifest,37,37,dir);
    assert(header and manifest.count==10000);
    local row=5000*32+25; -- low byte of the PIMP tint
    local tinted=records:sub(1,row-1)..string.char(255-records:byte(row))..records:sub(row+1);
    manifest.count=60000;
    local extra=assert(M.NativeMessage(manifest,63,63,dir));
    local name="ImpostorStreamCheck";
    assert(not ParaUI.GetUIObject(name):IsValid());
    local ui=ParaUI.CreateUIObject("container",name,"_lt",0,0,1,1);
    ui.background="";ui:AttachToRoot();
    local result={samples={}};
    T.StreamResult=result;
    local phase=0;
    local function clear()
        assert(send("63 63 0 0","") and send(header,records));
    end
    local function step()
        if phase==0 then
            assert(send(header,tinted));
            phase=1;
            return;
        end
        local state=T.State();
        result.samples[#result.samples+1]={cards=state.cards,bytes=state.upload};
        assert(#result.samples<=12 and state.upload<=1048576,"upload budget or timeout");
        if phase==1 then
            assert(state.cards==10000 and state.upload==48,"single tint must update one instance");
            assert(send(extra,records:rep(6)));
            phase=2;
        elseif phase==2 then
            assert(state.cards<=65536 and state.cards>result.samples[#result.samples-1].cards,"invalid upload progress");
            if state.cards==65536 then clear();phase=3 end
        elseif phase==3 then
            assert(state.regions==1 and state.cards==10000 and state.draws==2,"failed to restore ridge");
            phase=4;
        else
            assert(state.cards==10000 and state.upload==0,"stationary view uploaded again");
            result.passed=true;
        end
    end
    ui:SetScript("onframemove",function()
        if ParaWorld.GetWorldDirectory()~=dir then ParaUI.Destroy(name);return end
        local ok,err=pcall(step);
        if not ok or result.passed then
            ParaUI.Destroy(name);
            if not ok then result.error=tostring(err);clear() end
        end
    end);
end
-- The Windows tick clock can quantize intervals to 15.6 ms. Read QPC without
-- changing timer resolution. Other clients retain the engine's millisecond clock.
local function frameClock()
    local ok,now=pcall(function()
        local ffi=require("ffi");
        if not ffi or ffi.os~="Windows" then return end
        ffi.cdef[[
            int __stdcall QueryPerformanceCounter(int64_t*);
            int __stdcall QueryPerformanceFrequency(int64_t*);
        ]];
        local counter=ffi.new("int64_t[1]");
        local read=ffi.C.QueryPerformanceCounter;
        if ffi.C.QueryPerformanceFrequency(counter)==0 then return end
        local ms=1000/tonumber(counter[0]);
        if read(counter)==0 then return end
        return function() read(counter);return tonumber(counter[0])*ms end
    end);
    if ok and now then return now,"QPC" end
    local seconds=ParaGlobal.getAccurateTime;
    return function() return seconds()*1000 end,"getAccurateTime";
end

local function ridgePose()
    DistantDepthQA.Pose(64,4096,19408,82,19336,math.pi/2,.10);
end

-- Position alone does not fix the view. Gravity can move the player between
-- onframemove and culling, even if every callback sets the very same position.
local function fixedRidge()
    ridgePose();
    ParaUI.Destroy("DistantQAView");
    local p,cam=ParaScene.GetPlayer(),ParaCamera.GetAttributeObject();
    local x,y,z=G.BlockEngine:real(19408,82,19336);
    local fov=cam:GetField("FieldOfView",math.pi/3);
    local arc=math.atan(math.tan(fov/2)*cam:GetField("AspectRatio",16/9));
    local attr=p:GetAttributeObject();
    local external=attr:GetField("IsControlledExternally",false);
    attr:SetField("IsControlledExternally",true);
    local function turn(fraction)
        local yaw=math.pi/2+arc*fraction;
        p:SetPosition(x,y,z);
        cam:SetField("CameraObjectDistance",.1);
        cam:SetField("CameraLiftupAngle",.10);
        cam:SetField("CameraRotY",yaw);
        return yaw;
    end
    local function release()
        if attr:IsValid() then attr:SetField("IsControlledExternally",external) end
    end
    return turn,release;
end

-- Compare the cached view against a forced rebuild of the same saved region.
-- Approach the edge from both directions. Leave the on-disk fixture untouched.
function T.CheckSettledView()
    local dir=world();
    local name="ImpostorSamples";
    assert(not ParaUI.GetUIObject(name):IsValid(),"impostor measurement already running");
    local send=assert(ParaTerrain.PublishDistantImpostorRegion);
    local s=T.State();
    assert(s.regions==1 and s.cards==10000 and s.draws==2 and s.upload==0,"expected the warm ridge pose");
    local bytes=assert(M.Read(path(37,37):gsub("%.xml$",".imp"),8*1024*1024));
    local manifest=assert(M.Decode(bytes,nil,true));
    local header,records=M.NativeMessage(manifest,37,37,dir);
    assert(header and manifest.count==10000);
    local cam=ParaCamera.GetAttributeObject();
    -- At the 1280x720 ridge, .9406 -> .9407 crosses one sphere inside the angular tolerance.
    local fractions={.94,.9406,.9407,.9406,.94,.98,.90,.94,.85,1,.94,0};
    local result={samples={}};
    T.SettledResult=result;
    local ui=ParaUI.CreateUIObject("container",name,"_lt",0,0,1,1);
    ui.background="";ui:AttachToRoot();
    local turn,release=fixedRidge();
    local frame,index,before,eye=0,1;
    local function step()
        local fraction=fractions[(index-1)%#fractions+1];
        turn(fraction);
        frame=frame+1;
        if frame==24 then
            before=T.State();
            eye=cam:GetField("Eye position",{0,0,0});
            assert(send(header,records));
        elseif frame==32 then
            local after=T.State();
            local pos=cam:GetField("Eye position",{0,0,0});
            result.samples[index]={fraction=fraction,visible=before.visible,rebuilt=after.visible};
            for k=1,3 do assert(eye[k]==pos[k],"camera moved during rebuild") end
            assert(before.visible>0 and before.visible==after.visible and before.draws==2 and after.draws==2,"settled view mismatch");
            assert(before.upload==0 and after.upload==0,"stationary upload");
            if index>#fractions then
                assert(before.visible==result.samples[index-#fractions].visible,"repeat visit mismatch");
            end
            if index==2*#fractions then result.passed=true end
            frame,index=0,index+1;
        end
    end
    ui:SetScript("onframemove",function()
        local same=ParaWorld.GetWorldDirectory()==dir;
        local ok,err;
        if same then ok,err=pcall(step) end
        if not ok or result.passed then
            ParaUI.Destroy(name);
            release();
            if not ok then result.error=tostring(err or "world changed") end
            if same then ridgePose() end
        end
    end);
end

local function measure(label,duration,withGPU,frames,token)
    local dir=world();
    assert(not ParaUI.GetUIObject("ImpostorSamples"):IsValid(),"impostor measurement already running");
    local clock,source=frameClock();
    -- Prepare the optional Web marker outside the sampled callback.
    local bridge,marker;
    if type(token)=="string" and token~="" and System.os.IsEmscripten() then
        bridge=ParaEngine.GetAttributeObject();
        marker=commonlib.Json.Encode({target="emscripten",msgname="DistantImpostorQA.FirstFrame",msgdata=token});
    end
    local last,start;
    local file="temp/impostor-"..label..".csv";
    local data={"t,frame_ms,visible,batches,bakeViews,baked,diskHits,poolBytes,uploadBytes,quality,changes,effective,cpuMs"};
    local r=renderer();
    local restore=withGPU and not r:GetField("DistantGPUTiming",false);
    if withGPU then
        r:SetField("DistantGPUTiming",true);
        data[1]=data[1]..",gpuSample,terrainGPUms,impostorGPUms,compositeGPUms";
    end
    local turn,release,yaw;
    if frames then
        turn,release=fixedRidge();
        yaw=turn(0);
        data[1]=data[1]..",frame,commandYaw,terrainUploadBytes,path";
    end
    -- Keep the absolute QPC timestamps for matching DXGI batches. A clock
    -- relative to process start cannot be used for that comparison.
    if source=="QPC" then data[1]=data[1]..",qpc_ms" end
    local ui=ParaUI.CreateUIObject("container","ImpostorSamples","_lt",0,0,1,1);ui.background="";ui:AttachToRoot();
    local s,row={},{};
    -- Let the fixed eye and its initial instance upload settle before frame 1.
    local warmup=frames and 4 or 0;
    local base=withGPU and 17 or 13;
    local timestamp=base+(frames and 4 or 0)+1;
    local function finish()
        ParaUI.Destroy("ImpostorSamples");
        if release then release() end
        if restore and r:IsValid() then r:SetField("DistantGPUTiming",false) end
    end
    local function record()
        if warmup>0 then
            yaw=turn(0);
            warmup=warmup-1;
            return;
        end
        local t=clock();
        if not start then
            if marker then
                bridge:SetField("SendMsgToJS",marker);
                -- Single-thread Web dispatch is synchronous. Start just after the page timestamp.
                t=clock();
            end
            start,last=t,t;
        end
        -- Reuse both tables and read only the columns that are recorded.
        readStats(r,s);
        row[1],row[2],row[3],row[4],row[5],row[6]=t-start,t-last,s.visible,s.draws,s.views,s.baked;
        row[7],row[8],row[9],row[10],row[11],row[12]=s.hits,s.pool,s.upload,s.quality,s.changes,s.effective;
        row[13]=r:GetField("DistantTerrainCPUms",-1);
        if withGPU then
            row[14],row[15]=r:GetField("DistantGPUSample",0),r:GetField("DistantTerrainGPUms",-1);
            row[16],row[17]=r:GetField("DistantImpostorGPUms",-1),r:GetField("DistantCompositeGPUms",-1);
        end
        local frame=#data;
        if frames then
            row[base+1],row[base+2]=frame,yaw;
            row[base+3],row[base+4]=r:GetField("DistantUploadBytes",-1),r:GetField("DistantTerrainPath",-1);
        end
        if source=="QPC" then row[timestamp]=string.format("%.4f",t) end
        data[frame+1]=table.concat(row,",");
        last=t;
        if frames and frame<frames then
            yaw=turn(.5*(1-math.cos(2*math.pi*frame/(frames-1))));
        elseif frames or t-start>=duration then
            return true;
        end
    end
    ui:SetScript("onframemove",function()
        if ParaWorld.GetWorldDirectory()~=dir then finish();return end
        local ok,done=pcall(record);
        if not ok or done then
            finish();
            if frames then ridgePose() end
            assert(ok,done);
            local f=ParaIO.open(file,"w");assert(f:IsValid());f:WriteString(table.concat(data,"\n"));f:close();
        end
    end);
    return {clock=source,file=file,frames=frames};
end

-- Measure(label,60000,true) opts into asynchronous path-2 GPU timing. Count each
-- positive gpuSample once. The three times describe the same earlier submission.
function T.Measure(label,duration,withGPU,token)
    return measure(label,duration,withGPU,nil,token);
end

-- Start with 10,000 resident cards. Turn one horizontal half-FOV and return.
-- Sweep("turn",721,true) records 721 poses and 720 intervals; the first frame_ms is zero.
function T.Sweep(label,frames,withGPU,token)
    assert(frames>=3 and frames%1==0,"expected at least three frames");
    return measure(label,nil,withGPU,frames,token);
end
