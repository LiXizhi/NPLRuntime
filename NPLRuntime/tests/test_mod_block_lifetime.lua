-- Run as NPL through paracraft-cli. A named world keeps the active scene intact.
-- The Food mod unregisters a whole palette while chunks still contain stations.
local B = ParaBlockWorld
local world = B.GetWorld("ModBlockLifetimeTest")
local path = ParaIO.GetWritablePath() .. "temp/mod_block_lifetime/"
assert(ParaWorld.NewEmptyBlockWorld(path, 512, 64) ~= "", "cannot create test world")
B.EnterWorld(world, path)
local function run()
    B.GetBlockAttributeObject(world):SetField("UseAsyncLoadWorld", false)
    B.LoadRegion(world, 16, 8, 16)
    assert(B.RegisterBlockTemplate(world, 1, 1))
    assert(not B.UnregisterBlockTemplate(world, 1), "removed a built-in template")
    for i = 0, 9 do
        assert(B.RegisterBlockTemplate(world, 2500+i, {attFlag=129, categoryID=10+i}))
        B.SetBlockId(world, 12+i, 8, 16, 2500+i)
        B.SetBlockData(world, 12+i, 8, 16, 100+i)
    end
    for pass = 1, 10 do
        for i = 0, 9 do
            assert(B.UnregisterBlockTemplate(world, 2500+i))
            assert(not B.UnregisterBlockTemplate(world, 2500+i), "still registered")
        end
        -- A missing template cannot place a new block. Existing cells retain
        -- their IDs even when an unrelated mod registers in the meantime.
        B.SetBlockId(world, 24, 8, 16, 2500)
        assert(B.GetBlockId(world, 24, 8, 16) == 0)
        assert(B.RegisterBlockTemplate(world, 2600, 1))
        local flags = pass % 2 == 1 and 65 or 129
        for i = 9, 0, -1 do
            assert(B.GetBlockId(world, 12+i, 8, 16) == 2500+i, "placed block lost its ID")
            local category = pass*100+i
            assert(B.RegisterBlockTemplate(world, 2500+i, {attFlag=flags, categoryID=category}))
            assert(B.GetBlockData(world, 12+i, 8, 16) == 100+i, "block data changed")
            -- FindFirstBlock reads the chunk's template, independent of the registry.
            assert(B.FindFirstBlock(world, 12+i, 7, 16, 4, 1, flags-1, category) == 1,
                "chunk did not see replacement model and category")
        end
        assert(B.UnregisterBlockTemplate(world, 2600))
    end
end
local ok, err = pcall(run)
B.LeaveWorld(world)
assert(ok, err)
return true
