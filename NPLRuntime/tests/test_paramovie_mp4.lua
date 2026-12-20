--[[
Title: Exercise both ParaMovie inputs from a loaded desktop NPL main state.
The optional sample should show red above blue, then green above black.
]]
local Test=NPL.export()

function Test.RecordRGB()
    local m=ParaMovie
    assert(m.IsMP4Supported() and m.BeginMP4RGB,"Build the native MP4 backend")
    local path=ParaIO.GetWritablePath().."temp/ParaMovie/rgb_"..ParaGlobal.GenerateUniqueID()..".mp4"
    ParaIO.CreateDirectory(path)
    local w,h=130,82
    local function clean()
        assert(not ParaIO.DoesFileExist(path,false) and not ParaIO.DoesFileExist(path..".part",false))
    end
    local function frame(a,b)
        return string.rep(a,w*h/2)..string.rep(b,w*h/2)
    end
    local a=frame(string.char(255,0,0),string.char(0,0,255))
    local b=frame(string.char(0,255,0),string.char(0,0,0))
    local function begin()
        assert(m.BeginMP4RGB(path,w,h,10),m.GetMP4Error())
    end
    local function emit(s)
        assert(m.WriteMP4RGBFrame(s),m.GetMP4Error())
    end
    clean()
    assert(not m.WriteMP4RGBFrame(a))
    assert(not m.BeginMP4RGB(path,0,0,10))
    assert(not m.BeginMP4RGB(path,131,h,10))
    assert(not m.BeginMP4RGB(path,w,h,0))
    assert(not m.BeginMP4RGB(path..".txt",w,h,10))
    clean()
    begin()
    local ok,err=pcall(function()
        assert(not m.EndMP4())
        clean()
        for _,n in ipairs({-1,1}) do
            begin()
            assert(not m.WriteMP4RGBFrame(string.rep("x",w*h*3+n)))
            assert(#m.GetMP4Error()>0)
            clean()
        end
        begin()
        emit(a)
        m.CancelMP4()
        clean()
        assert(m.BeginMP4(path,w,h,10),m.GetMP4Error())
        assert(not m.BeginMP4RGB(path,w,h,10) and not m.WriteMP4RGBFrame(a))
        assert(m.WriteMP4Frame(),m.GetMP4Error())
        m.CancelMP4()
        clean()
        begin()
        assert(not m.BeginMP4(path,w,h,10) and not m.WriteMP4Frame())
        emit(a)
        emit(b)
        assert(m.EndMP4(),m.GetMP4Error())
        assert(ParaIO.GetFileSize(path)>0 and not ParaIO.DoesFileExist(path..".part",false))
        assert(not m.BeginMP4RGB(path,w,h,10))
    end)
    if not ok then m.CancelMP4();error(err) end
    return path
end

function Test.RecordScreen()
    local movie=ParaMovie
    assert(movie.IsMP4Supported and movie.IsMP4Supported(),"MP4 support is unavailable")
    local path=ParaIO.GetWritablePath().."temp/ParaMovie/check_"..ParaGlobal.GenerateUniqueID()..".mp4"
    ParaIO.CreateDirectory(path)
    local function exists(p) return ParaIO.DoesFileExist(p,false) end
    local function start() return movie.BeginMP4(path,640,360,25) end
    local function frame() assert(movie.WriteMP4Frame(),movie.GetMP4Error()) end
    local function clean() assert(not exists(path) and not exists(path..".part"),"Partial file left over") end
    clean()
    assert(not movie.BeginMP4(path,641,360,25))
    assert(not movie.BeginMP4(path,640,360,0))
    assert(not movie.BeginMP4(path..".txt",640,360,25))
    clean()
    assert(start(),movie.GetMP4Error())
    local ok,err=pcall(function()
        assert(not start(),"A second capture took over")
        assert(not movie.EndMP4(),"An empty recording succeeded")
        clean()
        assert(start(),movie.GetMP4Error())
        frame()
        movie.CancelMP4()
        clean()
        assert(start(),movie.GetMP4Error())
        for i=1,4 do frame() end
        assert(movie.EndMP4(),movie.GetMP4Error())
        assert(not exists(path..".part") and exists(path),"Finalization failed")
        local size=ParaIO.GetFileSize(path)
        assert(size>0 and not start() and ParaIO.GetFileSize(path)==size,"Overwrite or empty file")
    end)
    if not ok then movie.CancelMP4(); error(err) end
    return {path=path,frames=4,bytes=ParaIO.GetFileSize(path)}
end

function Test.Run()
    return {rgb=Test.RecordRGB(),screen=Test.RecordScreen()}
end
