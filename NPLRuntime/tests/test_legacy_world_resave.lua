-- Run against a disposable copy of the authored DesignHouse/test world.
-- Use phase=inspect on the old engine, phase=edit on the new engine, then
-- copy the saved world back and run phase=verify on the old engine.
NPL.load("(gl)script/apps/Aries/main_loop.lua");
local started;

local function check(engine, phase)
    local world = ParaWorld.GetWorldDirectory();
    assert(world:match("/_legacy_resave_[^/]+/$"));
    assert(math.abs(engine.region_width - 533.3333) < 0.00004);
    assert(math.abs(engine.offset_y + 128 * engine.blocksize) < 0.00001);
    local movie = assert(engine:GetBlockEntity(19200, 5, 19198));
    assert(movie.class_name == "EntityMovieClip");
    assert(engine:GetBlockId(19200, 5, 19198) == 228);
    local player = ParaScene.GetPlayer();
    local px, py, pz = player:GetPosition();
    local bx, by, bz = engine:block(px, py, pz);
    assert(bx == 19200 and by == 5 and bz == 19200);

    local x, y, z = 19203, 12, 19200;
    if phase == "inspect" or phase == "edit" then
        assert(engine:GetBlockId(x, y, z) == 0 and engine:GetBlockId(x, 4, z) > 0);
    end
    if phase == "edit" then
        engine:SetBlock(x, 4, z, 0);
        engine:SetBlock(x, y, z, 1, 7);
        GameLogic.SetModified();
        assert(GameLogic.SaveAll(true) ~= false, "world save failed");
    end
    local config = ParaIO.open(world.."worldconfig.txt", "r");
    assert(config:IsValid());
    local text = config:GetText();
    config:close();
    assert(not text:find("BlockCoordinateVersion", 1, true), "legacy world marked as a new grid");
    local region = ParaIO.open(world.."blockWorld.lastsave/37_37.raw", "r");
    assert(region:IsValid());
    local magic, version = region:ReadUInt(), region:ReadWord();
    region:close();
    assert(magic == 0x626c6f64 and version == 0x0100, "legacy region format changed");
    if phase ~= "inspect" then
        assert(engine:GetBlockId(x, 4, z) == 0, "deleted block reappeared");
        assert(engine:GetBlockId(x, y, z) == 1 and engine:GetBlockData(x, y, z) == 7);
        local rx, ry, rz = engine:real(x, y+1, z);
        local hit = ParaTerrain.Pick(rx, ry, rz, 0, -1, 0, 3, {}, 0xffffffff);
        assert(hit.blockX == x and hit.blockY == y and hit.blockZ == z);
        assert(math.abs(hit.length - engine.blocksize/2) < 0.001);
        log(string.format("LEGACY_EDIT block=%d,%d,%d data=7 hit=%.7f\n", x, y, z, hit.length));
    end
    log(string.format("LEGACY_WORLD size=%.12f offset=%.12f player=%.7f,%.7f,%.7f movie=%d,%d,%d\n",
        engine.blocksize, engine.offset_y, px, py, pz, 19200, 5, 19198));
end

NPL.this(function()
    NPL.activate("(gl)script/apps/Aries/main_loop.lua", {});
    if started then return end
    started = true;
    local phase = ParaEngine.GetAppCommandLineByParam("phase", "");
    local ticks = 0;
    commonlib.Timer:new({callbackFunc=function(timer)
        ticks = ticks + 1;
        local engine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
        if ticks > 160 then log("LEGACY_FAIL world load timeout\n"); ParaGlobal.Exit(1); return end
        if ticks < 8 or not GameLogic or not GameLogic.is_started or not GameLogic.GetPlayer()
            or not engine:GetBlockEntity(19200, 5, 19198) then return end
        timer:Change();
        local ok, err = pcall(function()
            assert(phase == "inspect" or phase == "edit" or phase == "verify", "invalid phase");
            check(engine, phase);
        end);
        if not ok then log("LEGACY_FAIL "..tostring(err).."\n") end
        ParaGlobal.Exit(ok and 0 or 1);
    end}):Change(250, 250);
end)
