-- Run as a bootstrapper with a disposable working directory.
-- baseline=true runs the legacy cases on a client predating configurable widths.
local started;
local function run()
    local legacy = 533.33331298828125 / 512;
    local baseline = ParaEngine.GetAppCommandLineByParam("baseline", "false") == "true";
    local result = assert(ParaIO.open("coordinate-results.txt", "w"));
    local function record(line)
        result:WriteString(line .. "\n");
    end
    local function open(name, width)
        local path = "coordinate-fixtures/" .. name;
        local config;
        if width then
            config = ParaWorld.NewEmptyBlockWorld(path, width, 64);
        else
            config = ParaWorld.NewEmptyWorld(path, 533.3333, 64);
        end
        assert(config ~= "", "creation failed: " .. name);
        if not baseline then
            local file = ParaIO.open(path .. "/flat.txt", "r");
            assert(file and file:IsValid(), "missing terrain config");
            local terrain = file:GetText(0, -1);
            file:close();
            local heightmap = terrain:match("Heightmapfile%s*=%s*([^%s]+)");
            assert(heightmap == "_emptyworld/flat.raw" or
                (heightmap == "%WORLD%/flat.raw" and ParaIO.DoesFileExist(path .. "/flat.raw", true)),
                "non-portable terrain file: " .. tostring(heightmap));
            if heightmap == "%WORLD%/flat.raw" then
                local clone = path .. "-clone-" .. ParaGlobal.GenerateUniqueID();
                assert(ParaWorld.NewWorld(clone .. "/", config) ~= "");
                assert(ParaIO.DoesFileExist(clone .. "/flat.raw", true), "clone lost its terrain");
            end
        end
        local world = ParaBlockWorld.GetWorld(name);
        local scale = width and width / 512 or legacy;
        local origin = width and 0 or -128 * scale;
        ParaBlockWorld.SetBlockWorldYOffset(world, origin);
        ParaBlockWorld.EnterWorld(world, path);
        local attr = ParaBlockWorld.GetBlockAttributeObject(world);
        if width then
            assert(attr:GetField("BlockRegionWidth", -1) == width);
            assert(attr:GetField("BlockCoordinateVersion", 0) == 1);
        end
        attr:SetField("UseAsyncLoadWorld", false);
        ParaBlockWorld.RegisterBlockTemplate(world, 1, 1);
        return {world = world, size = scale, origin = origin, name = name, config = config};
    end
    local function check(fixture)
        local w, size, origin = fixture.world, fixture.size, fixture.origin;
        for _, x in ipairs({15, 16, 511, 512}) do
            for _, y in ipairs({-17, -1, 0, 16}) do
                ParaBlockWorld.LoadRegion(w, x, y, 16);
                ParaBlockWorld.SetBlockId(w, x, y, 16, 1);
                assert(ParaBlockWorld.GetBlockId(w, x, y, 16) == 1, "placement failed");
                local hit = ParaBlockWorld.Pick(w, (x+0.5)*size, origin+(y+1.5)*size, 16.5*size,
                    0, -1, 0, 2*size, {}, 0xffffffff);
                assert(hit.blockX == x and hit.blockY == y and hit.blockZ == 16, "incorrect hit: " .. fixture.name .. " " .. x .. "," .. y);
                assert(math.abs(hit.length - size/2) < 0.0001, "incorrect hit distance");
                record(string.format("%s %d %d %d %.7f", fixture.name, x, y, hit.side, hit.length));
                ParaBlockWorld.SetBlockId(w, x, y, 16, 0);
            end
        end
        ParaBlockWorld.SetBlockId(w, 512, 0, 16, 1);
        local hit = {};
        local samples = {};
        for repeatIndex = 1, 7 do
            local start = ParaGlobal.getAccurateTime();
            for i = 1, 100000 do
                ParaBlockWorld.Pick(w, 512.5*size, origin+1.5*size, 16.5*size, 0, -1, 0, 2*size, hit, 0xffffffff);
            end
            samples[repeatIndex] = ParaGlobal.getAccurateTime() - start;
        end
        table.sort(samples);
        record(string.format("pick100k %s %.6f", fixture.name, samples[4]));
    end
    local old = open("legacy", nil);
    check(old);
    if not baseline then
        local unit = open("unit", 512);
        for _, width in ipairs({256, 1024, 640.25}) do
            local custom = open("custom-" .. tostring(width):gsub("%.", "_"), width);
            check(custom);
            check(unit);
            ParaBlockWorld.LeaveWorld(custom.world);
        end
        check(old);
        ParaBlockWorld.LeaveWorld(unit.world);
        for _, invalid in ipairs({0, -1, math.huge, 0/0, 1e-45, 255.99, 1024.01}) do
            assert(ParaWorld.NewEmptyBlockWorld("coordinate-fixtures/invalid", invalid, 64) == "");
        end
        assert(not ParaIO.DoesFileExist("coordinate-fixtures/invalid/worldconfig.txt", true));
    end
    ParaBlockWorld.LeaveWorld(old.world);
    record("PASS");
    result:close();
end
NPL.this(function()
    if started then return end
    started = true;
    local ok, err = pcall(run);
    if not ok then log("Coordinate test failed: " .. tostring(err) .. "\n") end
    ParaGlobal.Exit(ok and 0 or 1);
end);
