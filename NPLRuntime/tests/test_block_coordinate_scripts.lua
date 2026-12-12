-- Bootstrap with the matching ParaWorld scripts on the search path and an isolated writable directory.
local started;
local function run()
    NPL.load("(gl)script/ide/commonlib.lua");
    NPL.load("(gl)script/ide/timer.lua");
    NPL.load("(gl)script/ide/LuaXML.lua");
    NPL.load("(gl)script/apps/Aries/Creator/Game/block_engine.lua");
    NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/BlockTemplateTask.lua");
    local engine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
    local template = commonlib.gettable("MyCompany.Aries.Game.Tasks.BlockTemplate");
    local creator = commonlib.gettable("MyCompany.Aries.Creator.WorldCommon");
    local output = ParaIO.open("coordinate-script-results.txt", "w");
    local modes = { "legacy", 512, 1024, 256, 640.25 };
    local baseline = ParaEngine.GetAppCommandLineByParam("baseline", "false") == "true";
    if baseline then modes = {"legacy"} end
    local function connect(mode)
        local path = "coordinate-script-worlds/" .. tostring(mode):gsub("%.", "_");
        local config = path .. "/worldconfig.txt";
        if not ParaIO.DoesFileExist(config, true) then
            if mode == "legacy" then
                assert(ParaWorld.NewEmptyWorld(path, 533.3333, 64) ~= "");
            else
                assert(creator.CreateBlockWorldFiles(path, nil, true, true, false, mode) == true);
            end
        end
        ParaScene.CreateWorld("", 32000, config);
        engine:Connect();
        if mode ~= "legacy" then
            assert(engine.blocksize == mode / 512 and engine.offset_y == 0, "incorrect scale or origin");
        end
    end
    local function close(a, b, tolerance) return math.abs(a-b) <= (tolerance or 0.00001) end
    for i, mode in ipairs(modes) do
        connect(mode);
        local size, origin = engine.blocksize, engine.offset_y;
        for _, by in ipairs({-256, -17, -1, 0, 1, 9000}) do
            local x, y, z = engine:real_min(512, by, 16);
            assert(close(x, 512*size) and close(y, origin+by*size) and close(z, 16*size));
            local bx, blockY, bz = engine:block(engine:real(512, by, 16));
            assert(bx == 512 and blockY == by and bz == 16);
        end
        local sum = 0;
        local before = ParaGlobal.getAccurateTime();
        for j = 1, 1000000 do
            local x, y, z = engine:real(15+j%512, j%17-8, 16);
            local bx, by, bz = engine:block(x, y, z);
            sum = sum + bx + by + bz;
        end
        output:WriteString(string.format("convert1m %s %.6f checksum=%d\n", tostring(mode), ParaGlobal.getAccurateTime()-before, sum));
        if not baseline then
            local task = template:new({params={pivot="512,-17,16"}, blocks={{0,0,0,1,0}},
                liveEntities={{name="entity", attr={x=0.25*size, y=origin+0.75*size, z=0.5*size}}}});
            local file = ParaIO.open("coordinate-source-" .. i .. ".blocks.xml", "w");
            local xml = assert(task:SaveTemplateToString());
            file:WriteString(xml);
            file:close();
            if mode == "legacy" then
                local historical = ParaIO.open("coordinate-source-unmarked.blocks.xml", "w");
                -- Historical writers stored a signed pivot verbatim and used
                -- compact numeric payloads without coordinate metadata.
                historical:WriteString('<pe:blocktemplate pivot="512,-17,16"><pe:blocks>' ..
                    commonlib.serialize_compact(task.blocks, true) .. '</pe:blocks><pe:entities>' ..
                    commonlib.serialize_compact(task.liveEntities, true) .. '</pe:entities></pe:blocktemplate>');
                historical:close();
            end
        end
        engine:Disconnect();
    end
    if not baseline then
        for _, destination in ipairs(modes) do
            connect(destination);
            for i, source in ipairs(modes) do
                for _, absolute in ipairs({false, true}) do
                    local task = template:new({UseAbsolutePos=absolute});
                    local ok, blocks, entities = task:LoadTemplateToMemory("coordinate-source-" .. i .. ".blocks.xml");
                    assert(ok and #blocks == 1 and #entities == 1);
                    local x, y, z = 0, 0, 0;
                    if absolute then x, y, z = 512, -17, 16 end
                    assert(blocks[1][1] == x and blocks[1][2] == y and blocks[1][3] == z);
                    local attr = entities[1].attr;
                    local size = engine.blocksize;
                    -- Historical compact NPL numbers have five decimal places in source scene units.
                    local sourceSize = source == "legacy" and 533.3333/512 or source/512;
                    local tolerance = 0.0000101 * size/sourceSize;
                    assert(close(attr.x, (x+0.25)*size, tolerance) and close(attr.y, engine.offset_y+(y+0.75)*size, tolerance)
                        and close(attr.z, (z+0.5)*size, tolerance),
                        string.format("%s to %s absolute=%s got %.12g %.12g %.12g", tostring(source), tostring(destination), tostring(absolute), attr.x, attr.y, attr.z));
                end
            end
            local historical = template:new({UseAbsolutePos=true});
            local ok, blocks, entities = historical:LoadTemplateToMemory("coordinate-source-unmarked.blocks.xml");
            assert(ok and blocks[1][2] == -17);
            assert(close(entities[1].attr.y, engine.offset_y - 16.25 * engine.blocksize, 0.0000101 * engine.blocksize / (533.3333/512)));
            engine:Disconnect();
        end
    end
    output:WriteString("PASS\n");
    output:close();
end
NPL.this(function()
    if started then return end
    started = true;
    local ok, err = pcall(run);
    if not ok then log("Coordinate script test failed: " .. tostring(err) .. "\n") end
    ParaGlobal.Exit(ok and 0 or 1);
end);
