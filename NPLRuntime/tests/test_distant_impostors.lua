-- Acceptance fixture for an isolated copy of the phase-two ridge world.
-- Use a world name containing DepthImpostors. Load the phase-one and phase-two
-- camera fixtures, then call Load(), Calibrate(true), Write(4000) or Write(10000).
-- Use Measure() to sample a camera run and Replay() to test disk residency.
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
function T.State()
    local raw=renderer():GetField("DistantImpostorStats","");
    local result={};local names={"regions","assets","visible","draws","views","baked","hits","pool","upload","quality","changes","effective","cards","meshes"};
    local i=1;for n in raw:gmatch("%d+") do result[names[i]]=tonumber(n);i=i+1 end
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
function T.Measure(label,duration)
    world();
    local last,start=ParaGlobal.timeGetTime(),ParaGlobal.timeGetTime();
    local data={"t,frame_ms,visible,batches,bakeViews,baked,diskHits,poolBytes,uploadBytes,quality,changes,effective,cpuMs"};
    local ui=ParaUI.CreateUIObject("container","ImpostorSamples","_lt",0,0,1,1);ui.background="";ui:AttachToRoot();
    ui:SetScript("onframemove",function()
        local t=ParaGlobal.timeGetTime();
        local s=T.State();
        data[#data+1]=table.concat({t-start,t-last,s.visible,s.draws,s.views,s.baked,s.hits,s.pool,s.upload,s.quality,s.changes,s.effective,renderer():GetField("DistantTerrainCPUms",0)},",");
        last=t;
        if t-start>=duration then
            local f=ParaIO.open("temp/impostor-"..label..".csv","w");f:WriteString(table.concat(data,"\n"));f:close();
            ParaUI.Destroy("ImpostorSamples");
        end
    end);
end
