-- Use independent copies of DesignHouse/test named _legacy_template_*.
-- Run phase=export with the new engine, copy the two .blocks.xml files into
-- the other copy, and run phase=import there with the historical engine/scripts.
NPL.load("(gl)script/apps/Aries/main_loop.lua");
local started;

local function check(engine, phase)
    local world = ParaWorld.GetWorldDirectory();
    assert(world:match("/_legacy_template_[^/]+/$"), "expected disposable legacy world");
    local size = engine.blocksize;
    assert(math.abs(size - 533.3333/512) < 1e-8);
    NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/BlockTemplateTask.lua");
    NPL.load("(gl)script/apps/Aries/Creator/Game/Tasks/SelectBlocksTask.lua");
    local game = MyCompany.Aries.Game;
    local Template = game.Tasks.BlockTemplate;
    local x, y, z = 19202, 10, 19200;
    local mx, my, mz = 19200, 5, 19198;
    local ex, ey, ez = (x+0.321234567)*size, engine.offset_y+(y+0.432345678)*size, (z+0.543456789)*size;
    if phase == "export" then
        engine:SetBlock(x, y, z, 1, 7);
        engine:SetBlock(x, -3, z, 1, 9);
        local model = game.EntityManager.EntityLiveModel:Create({x=ex,y=ey,z=ez},
            {name="entity",attr={class="LiveModel",x=ex,y=ey,z=ez,name="ExchangeModel"}});
        model:Attach();
    end
    local function same(actual, expected)
        assert(type(actual) == "number" and math.abs(actual - expected) < 1e-7,
            string.format("position %.12f expected %.12f", actual, expected));
    end
    for _, pivotY in ipairs({12, -17}) do
        local px, pz = 19201, 19199;
        local path = world.."exchange-"..pivotY..".blocks.xml";
        if phase == "export" then
            local bounds = mathlib.ShapeAABB:new();
            bounds:SetMinMax(mathlib.vector3d:new({x-1,y-1,z-1}), mathlib.vector3d:new({x+1,y+1,z+1}));
            local entities = game.Tasks.SelectBlocks.GetLiveEntitiesInAABB(bounds, {px,pivotY,pz});
            assert(entities and #entities == 1 and entities[1].attr.name == "ExchangeModel");
            local blocks = {{x-px,y-pivotY,z-pz,engine:GetBlockFull(x,y,z)},
                {mx-px,my-pivotY,mz-pz,engine:GetBlockFull(mx,my,mz)}};
            if pivotY < 0 then
                blocks[3] = {x-px,-3-pivotY,z-pz,engine:GetBlockFull(x,-3,z)};
                assert(blocks[3][4] == 1 and blocks[3][5] == 9, "source below-zero block");
            end
            assert(blocks[1][4] == 1 and blocks[1][5] == 7 and blocks[2][6]);
            local task = Template:new({filename=path, blocks=blocks, liveEntities=entities,
                params={pivot=string.format("%d,%d,%d",px,pivotY,pz), relative_motion="true",
                    player_pos=string.format("%d,%d,%d",px,pivotY,pz),
                    description=pivotY < 0 and string.rep("x", 11000) or nil}});
            assert(task:SaveTemplate());
            assert(blocks[1][2] == y-pivotY and task.params.pivot == string.format("%d,%d,%d",px,pivotY,pz));
        else
            local relative = Template:new({});
            local ok, blocks, entities = relative:LoadTemplateToMemory(path);
            local anchorY = engine.coordinateVersion and pivotY or math.max(0,pivotY);
            assert(ok and blocks[1][2] == y-anchorY);
            same(entities[1].attr.y, ey-anchorY*size);
            local absolute = Template:new({UseAbsolutePos=true,filename=path,blockX=mx+9,blockY=30,
                blockZ=mz+9,TeleportPlayer=true,nohistory=true,keepEntityReferences=true});
            ok, blocks, entities = absolute:LoadTemplateToMemory(path);
            assert(ok and blocks[1][1] == x and blocks[1][2] == y and blocks[1][3] == z);
            same(entities[1].attr.x, ex);
            same(entities[1].attr.y, ey);
            same(entities[1].attr.z, ez);
            engine:SetBlock(x,y,z,0);
            engine:SetBlock(mx,my,mz,0);
            assert(engine:GetBlockId(x,y,z) == 0 and not engine:GetBlockEntity(mx,my,mz));
            local player = game.EntityManager.GetFocus();
            local beforeX, beforeY, beforeZ = player:GetPosition();
            if pivotY < 0 then engine:SetBlock(x,-3,z,0) end
            assert(absolute:LoadTemplate(), "import failed");
            if pivotY < 0 then
                assert(engine:GetBlockId(x,-3,z) == 1 and engine:GetBlockData(x,-3,z) == 9, "below-zero block");
            end
            local afterX, afterY, afterZ = player:GetPosition();
            if pivotY >= 0 or engine.coordinateVersion then
                local tx, ty, tz = engine:real(px,pivotY,pz);
                same(afterX, tx);
                same(afterY, ty + engine.half_blocksize + 0.1);
                same(afterZ, tz);
            else
                same(afterX, beforeX);
                same(afterY, beforeY);
                same(afterZ, beforeZ);
            end
            assert(engine:GetBlockId(x,y,z) == 1 and engine:GetBlockData(x,y,z) == 7);
            assert(engine:GetBlockId(mx,my,mz) == 228 and engine:GetBlockEntity(mx,my,mz).class_name == "EntityMovieClip");
            local model = assert(absolute.entity_references and absolute.entity_references[1]);
            local rx, ry, rz = model:GetPosition();
            same(rx, ex);
            same(ry, ey);
            same(rz, ez);
            model:Destroy();
            assert(absolute:RemoveTemplate() and engine:GetBlockId(x,y,z) == 0 and engine:GetBlockId(mx,my,mz) == 0);
        end
        log(string.format("TEMPLATE_EXCHANGE %s pivot=%d file=%s\n", phase, pivotY, path));
    end
end

NPL.this(function()
    NPL.activate("(gl)script/apps/Aries/main_loop.lua", {});
    if started then return end
    started = true;
    local ticks = 0;
    commonlib.Timer:new({callbackFunc=function(timer)
        ticks = ticks + 1;
        if ticks > 160 then log("TEMPLATE_FAIL world load timeout\n"); ParaGlobal.Exit(1); return end
        local engine = commonlib.gettable("MyCompany.Aries.Game.BlockEngine");
        if ticks < 8 or not GameLogic or not GameLogic.is_started or not GameLogic.GetPlayer()
            or not engine:GetBlockEntity(19200,5,19198) then return end
        timer:Change();
        local phase = ParaEngine.GetAppCommandLineByParam("phase", "");
        local ok, err = pcall(function()
            assert(phase == "export" or phase == "import");
            check(engine, phase);
        end);
        if not ok then log("TEMPLATE_FAIL "..tostring(err).."\n") end
        ParaGlobal.Exit(ok and 0 or 1);
    end}):Change(250,250);
end)
