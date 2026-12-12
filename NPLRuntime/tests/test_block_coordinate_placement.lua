-- Run in a disposable flat Creator world created with regionWidth=1024.
NPL.load("(gl)script/apps/Aries/main_loop.lua");
local started;
local function check()
    local game = MyCompany.Aries.Game;
    local engine = game.BlockEngine;
    assert(engine.coordinateVersion == 1 and engine.blocksize == 2 and engine.offset_y == 0);
    NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/BlockTemplateTask.lua");
    NPL.load("(gl)script/apps/Aries/Creator/Game/Entity/EntityMovieClip.lua");
    local Template, Movie = game.Tasks.BlockTemplate, game.EntityManager.EntityMovieClip;
    local names = game.block_types.names;
    local worlds = MyCompany.Aries.Creator.WorldCommon;
    local function clone(parent, width)
        local path = "coordinate-clones/" .. ParaGlobal.GenerateUniqueID();
        assert(worlds.CreateBlockWorldFiles(path, parent, true, true, false, width) == true);
        local cfg = ParaIO.open(path.."/worldconfig.txt", "r");
        assert(cfg:IsValid());
        local content = cfg:GetText();
        cfg:close();
        assert(content:match("BlockCoordinateVersion%s*=%s*1"));
        return content;
    end
    local defaultPath = "coordinate-clones/" .. ParaGlobal.GenerateUniqueID();
    assert(worlds.CreateBlockWorldFiles(defaultPath, nil, true, true, false) == true);
    local defaultConfig = ParaIO.open(defaultPath.."/worldconfig.txt", "r");
    assert(defaultConfig:IsValid());
    local defaultText = defaultConfig:GetText();
    assert(not defaultText:find("BlockCoordinateVersion", 1, true));
    assert(math.abs(tonumber(defaultText:match("TileSize%s*=%s*([^%s]+)")) - 533.3333) < 0.00004);
    defaultConfig:close();
    NPL.load("(gl)script/apps/Aries/Creator/Game/ParacraftCLI/WorldManagement.lua");
    local cli = game.ParacraftCLI.WorldManagement;
    for _, size in ipairs({0.5, 1, 1.25, 2}) do
        local result = cli.Execute({operation="create", name="_grid_"..ParaGlobal.GenerateUniqueID(), block_size=size});
        assert(result.ok and result.status == "created", tostring(result.error));
        local config = ParaIO.open(result.worldPath.."worldconfig.txt", "r");
        local grid = config:GetText();
        config:close();
        assert(grid:match("BlockCoordinateVersion%s*=%s*1"));
        assert(tonumber(grid:match("TileSize%s*=%s*([^%s]+)")) == size * 512);
    end
    local unitPath = "coordinate-clones/"..ParaGlobal.GenerateUniqueID();
    assert(worlds.CreateBlockWorldFiles(unitPath, nil, true, true, false, nil, false) == true);
    local unitConfig = ParaIO.open(unitPath.."/worldconfig.txt", "r");
    local unitText = unitConfig:GetText();
    unitConfig:close();
    assert(unitText:match("BlockCoordinateVersion%s*=%s*1") and unitText:match("TileSize%s*=%s*512%s"));
    local candidatePath = "coordinate-clones/"..ParaGlobal.GenerateUniqueID();
    for _, size in ipairs({false, "1", 0/0, math.huge, 0.4999, 2.0001}) do
        assert(worlds.CreateBlockWorldFiles(candidatePath, nil, true, true, false, nil, nil, size) ~= true);
    end
    for _, width in ipairs({255, 1025}) do
        assert(worlds.CreateBlockWorldFiles(candidatePath, nil, true, true, false, width) ~= true);
    end
    assert(worlds.CreateBlockWorldFiles(candidatePath, nil, true, true, false, 512, nil, 2) ~= true);
    assert(worlds.CreateBlockWorldFiles(candidatePath, nil, true, true, false, nil, true, 1) ~= true);
    assert(not ParaIO.DoesFileExist(candidatePath.."/worldconfig.txt", true));
    local legacyPath = "coordinate-clones/" .. ParaGlobal.GenerateUniqueID();
    assert(worlds.CreateBlockWorldFiles(legacyPath, nil, true, true, false, nil, true) == true);
    local legacyConfig = ParaIO.open(legacyPath.."/worldconfig.txt", "r");
    assert(legacyConfig:IsValid());
    local text = legacyConfig:GetText();
    legacyConfig:close();
    assert(not text:find("BlockCoordinateVersion", 1, true));
    assert(math.abs(tonumber(text:match("TileSize%s*=%s*([^%s]+)")) - 533.3333) < 0.00004);
    local rejected = "coordinate-clones/" .. ParaGlobal.GenerateUniqueID();
    assert(worlds.CreateBlockWorldFiles(rejected, nil, true, true, false, 512, true) ~= true);
    assert(not ParaIO.DoesFileExist(rejected.."/worldconfig.txt", true));
    assert(worlds.CreateBlockWorldFiles(candidatePath, legacyPath, true, true, false, nil, false) ~= true);
    assert(worlds.CreateBlockWorldFiles(candidatePath, legacyPath, true, true, false) == true);
    local inherited = ParaIO.open(candidatePath.."/worldconfig.txt", "r");
    assert(inherited:IsValid() and inherited:GetText() == text, "legacy clone changed its grid");
    inherited:close();
    local parent = ParaWorld.GetWorldDirectory();
    assert(worlds.CreateBlockWorldFiles(rejected, parent, true, true, false, nil, true) ~= true);
    assert(worlds.CreateBlockWorldFiles(rejected, legacyPath, true, true, false, nil, true) == true);
    clone(parent);
    local cfg = clone(parent, 1024);
    assert(tonumber(cfg:match("TileSize%s*=%s*([^%s]+)")) == 1024);
    assert(worlds.CreateBlockWorldFiles("coordinate-clones/conflict", parent, true, true, false, 512) ~= true);
    assert(not ParaIO.DoesFileExist("coordinate-clones/conflict/worldconfig.txt", true));
    local bx, by, bz = engine:block(ParaScene.GetPlayer():GetPosition());
    bx, by = bx + 4, by + 2;
    local movie = Movie:new();
    local function key(value) return {times={0}, data={value}, ranges={{1,1}}} end
    movie:CreateNPC().serverdata = {timeseries={x=key(3), y=key(-62), z=key(5), parent=key({pos={1,2,3}})}};
    movie:CreateCamera().serverdata = {timeseries={lookat_y=key(-60), eye_dist=key(7), eye_rot_y=key(1)}};
    local source = Template:new({params={pivot=string.format("%d,%d,%d", bx, by, bz)},
        blocks={{0,0,0,names.MovieClip,0,movie:SaveToXMLNode()},
            {1,0,0,names.BlockModel,0,{name="entity",attr={offsetY=0.75}}}},
        liveEntities={{name="entity",attr={class="LiveModel",x=0.25,y=-63.5,z=0.375}}}});
    local xml = ParaXML.LuaXML_ParseString(assert(source:SaveTemplateToString()));
    local root = commonlib.XPath.selectNode(xml, "/pe:blocktemplate");
    root.attr.block_size, root.attr.block_origin_y = "0.5", "-64";
    local blocks = Template.ReadEditableBlocks(root, commonlib.XPath.selectNode(root, "/pe:blocks"));
    assert(blocks[2][6].attr.offsetY == 3);
    local convertedMovie = Movie:new();
    convertedMovie:LoadFromXMLNode(blocks[1][6]);
    local actor = convertedMovie.inventory:FindItem(names.TimeSeriesNPC).serverdata.timeseries;
    assert(actor.x.data[1] == 12 and actor.y.data[1] == 8 and actor.z.data[1] == 20);
    assert(actor.parent.data[1].pos[2] == 8);
    local camera = convertedMovie.inventory:FindItem(names.TimeSeriesCamera).serverdata.timeseries;
    assert(camera.lookat_y.data[1] == 16 and camera.eye_dist.data[1] == 28 and camera.eye_rot_y.data[1] == 1);
    local placement = Template:new({UseAbsolutePos=true, keepEntityReferences=true, nohistory=true});
    assert(placement:LoadTemplateFromXmlNode(xml, "coordinate-test.blocks.xml"));
    assert(ParaTerrain.GetBlockTemplateByIdx(bx,by,bz) == names.MovieClip);
    local placed = assert(placement.entity_references and placement.entity_references[1]);
    local x,y,z = placed:GetPosition();
    assert(x == 2*bx+1 and y == 2*by+2 and z == 2*bz+1.5);
    local function loadCube(name, attributes)
        local path = "coordinate-clones/"..name..".bmax";
        local file = ParaIO.open(path, "w");
        file:WriteString('<pe:blocktemplate '..attributes..'><pe:blocks>{{0,0,0,62,0}}</pe:blocks></pe:blocktemplate>');
        file:close();
        local asset = ParaAsset.LoadParaX("", path);
        asset:LoadAsset();
        return asset;
    end
    local oldCube = loadCube("old-cube", "");
    local unitCube = loadCube("unit-cube", 'block_coordinate_version="1" block_size="1"');
    local wideCube = loadCube("wide-cube", 'block_coordinate_version="1" block_size="2"');
    return function()
        if not (oldCube:IsLoaded() and unitCube:IsLoaded() and wideCube:IsLoaded()) then return end
        local function width(asset)
            local bounds = asset:GetBoundingBox({});
            return bounds.max_x - bounds.min_x;
        end
        local oldWidth, unitWidth, wideWidth = width(oldCube), width(unitCube), width(wideCube);
        assert(math.abs(unitWidth - 1) < 0.00001 and math.abs(wideWidth - 2) < 0.00001
            and math.abs(oldWidth - 533.3333/512) < 0.00001,
            string.format("BMax bounds %g, %g, %g", oldWidth, unitWidth, wideWidth));
        local file = ParaIO.open("coordinate-placement-results.txt", "w");
        file:WriteString("PASS BMax bounds, parent clone, movie, camera, model offset, live entity position, direct absolute placement\n");
        file:close();
        return true;
    end
end
NPL.this(function()
    NPL.activate("(gl)script/apps/Aries/main_loop.lua", {});
    if started then return end
    started = true;
    local settled, verifyAssets = 0, nil;
    local timer = commonlib.Timer:new({callbackFunc=function(self)
        if not GameLogic or not GameLogic.is_started or not GameLogic.GetPlayer() then return end
        local engine = MyCompany.Aries.Game.BlockEngine;
        local bx, _, bz = engine:block(ParaScene.GetPlayer():GetPosition());
        settled = settled + 1;
        if settled < 10 then return end
        if (engine:GetBlockId(bx, 4, bz) or 0) <= 0 then
            if settled > 80 then log("Timed out waiting for the flat test world\n"); ParaGlobal.Exit(1) end
            return;
        end
        local ok, result = pcall(verifyAssets or check);
        if not ok then
            log("Coordinate placement failed: "..tostring(result).."\n");
            ParaGlobal.Exit(1);
        elseif type(result) == "function" then
            verifyAssets = result;
        elseif result then
            self:Change();
            ParaGlobal.Exit(0);
        elseif settled > 80 then
            log("Timed out loading BMax fixtures\n");
            ParaGlobal.Exit(1);
        end
    end});
    timer:Change(500, 500);
end);
