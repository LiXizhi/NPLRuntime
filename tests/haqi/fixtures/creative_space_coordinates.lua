-- Bootstrap in an isolated Haqi runtime with the kids and teen town assets.
-- baseline=true reads the two public towns on an engine predating configurable grids.
local started;
local function run()
    NPL.load("(gl)script/ide/commonlib.lua");
    NPL.load("(gl)script/ide/timer.lua");
    NPL.load("(gl)script/apps/Aries/Creator/Game/block_engine.lua");
    NPL.load("(gl)script/apps/Aries/Creator/CreateOpenWorld.lua");
    local engine = MyCompany.Aries.Game.BlockEngine;
    local creator = MyCompany.Aries.Creator.CreateOpenWorld;
    -- CreateOpenWorld writes the author from the login session into tag.xml.
    commonlib.gettable("System.User").nid = "coordinate-test";
    local baseline = ParaEngine.GetAppCommandLineByParam("baseline", "false") == "true";
    local function publicTown(town, x, z)
        local config = "worlds/MyWorlds/"..town.."/"..town..".worldconfig.txt";
        assert(ParaIO.DoesAssetFileExist(config, true), config);
        ParaScene.CreateWorld("", 32000, config);
        local tile = ParaTerrain.GetAttributeObjectAt(x, z):GetField("Size", 0);
        assert(math.abs(tile - 533.3333) < 0.001, "public terrain width "..tile);
        if not baseline then
            local native = ParaTerrain.GetBlockAttributeObject();
            assert(native:GetField("BlockCoordinateVersion", -1) == 0);
            assert(math.abs(native:GetField("BlockRegionWidth", 0) - 533.3333) < 0.001);
        end
        assert(math.abs(engine.region_width - 533.3333) < 0.001);
        assert(math.abs(engine:real_min(512) - 533.3333) < 0.001);
        assert(math.abs(engine:block_float(engine:real_min(512)) - 512) < 1e-10 and engine:realY(0) == 0);
        local elevation = ParaTerrain.GetElevation(x, z);
        log(string.format("HAQI_COORDINATES %s width=%.7f elevation=%.7f\n", town, tile, elevation));
        return elevation;
    end
    local function visit(town, x, z, size)
        local before = publicTown(town, x, z);
        if baseline then return end
        local path, err = creator.CreateWorld({worldname=ParaGlobal.GenerateUniqueID(),
            creationfolder="coordinate-test/DesignHouse", world_generator="flat", block_size=size});
        assert(path, err);
        ParaScene.CreateWorld("", 32000, path.."/worldconfig.txt");
        engine:Connect();
        local expected = size and size*512 or 533.3333;
        local native = ParaTerrain.GetBlockAttributeObject();
        assert(native:GetField("BlockCoordinateVersion", -1) == (size and 1 or 0));
        assert(math.abs(native:GetField("BlockRegionWidth", 0) - expected) < 0.00004);
        assert(math.abs(engine.region_width - expected) < 0.00004 and math.abs(engine:real_min(512) - expected) < 0.00004);
        assert(engine.offset_y == (size and 0 or -128*engine.blocksize));
        engine:Disconnect();
        assert(publicTown(town, x, z) == before, "public terrain elevation changed after leaving Creative Space");
    end
    visit("61HaqiTown", 20193.3, 19996.9);
    visit("61HaqiTown", 20193.3, 19996.9, 1);
    visit("61HaqiTown_teen", 19901.17, 19382.21, 2);
end
NPL.this(function()
    if started then return end
    started = true;
    local ok, err = pcall(run);
    if ok then log("HAQI_COORDINATES PASS\n") else log("HAQI_COORDINATES FAIL "..tostring(err).."\n") end
    ParaGlobal.Exit(ok and 0 or 1);
end)
