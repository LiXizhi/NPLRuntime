# Fixed-step MP4 export with ParaMovie

For a simulation or a movie timeline, sample the scene at a known time, position the camera and overlays, then call `ParaMovie.WriteMP4Frame()` once. The render thread draws and reads the current frame before presentation. The frame number determines the timestamp. A slow machine takes longer to encode the same movie.

## Desktop build

Add the following flags to the [desktop client build](build-system.md). Point `FFMPEG_ROOT` at an SDK with `include/` and `lib/`, or let CMake find the system libraries.

```sh
-DNPLRUNTIME_MP4=ON -DFFMPEG_ROOT=/path/to/ffmpeg
```

The optional writer uses FFmpeg 5+ libraries `avformat`, `avcodec`, `swscale` and `avutil`. Enable the MP4 muxer and a CPU H.264 encoder in the SDK. The writer tries `libx264` then `libopenh264`. Use matching headers and runtime libraries, including transitive dependencies. Stage the libraries with the desktop application for offline use. The writer never invokes a command-line encoder. Physics, inference and audio are independent of this option. On Linux, also install matching JPEG development headers and libraries when using JPG world thumbnails.

The option defaults to OFF. Builds without it expose the NPL API and return `false` from `IsMP4Supported()`. Enabling it on server, Web, Android or iOS targets is unsupported. The verified configuration uses Linux SDL2, OpenGL, CPU rendering, libavformat 60 and libx264. Other backends need their own orientation, channel order, playback and packaging checks.

## NPL example

Run on the main render thread in a loaded world. This short example assumes `setSceneTime(t)` applies the complete state for time `t` in seconds. For longer clips, use a timer and render one frame per callback. Pause the live controller or use a separate replay session.

```lua
local function exportClip(path, setSceneTime)
    local movie = ParaMovie
    assert(movie.IsMP4Supported and movie.IsMP4Supported(), "MP4 unavailable")
    assert(movie.BeginMP4(path, 0, 0, 25), movie.GetMP4Error())
    local ok, err = pcall(function()
        for frame = 0, 49 do
            setSceneTime(frame / 25)
            assert(movie.WriteMP4Frame(), movie.GetMP4Error())
        end
        assert(movie.EndMP4(), movie.GetMP4Error())
    end)
    if not ok then
        movie.CancelMP4()
        error(err)
    end
end
```

| API | Contract |
| --- | --- |
| `IsMP4Supported()` | Checks the muxer and encoder. Screen capture also requires a live render device. |
| `BeginMP4(path, width, height, fps)` | Begins one session. Use a fresh writable local path ending in `.mp4`. Relative paths resolve below the engine writable directory. Existing final or partial paths are rejected. Use `0,0` for even back-buffer dimensions, or two even integers from 2 through 8192. The full image scales to that size. Use the same aspect ratio. FPS is an integer from 1 through 240. |
| `WriteMP4Frame()` | Synchronously draws the scene and visible UI, reads RGBA, accounts for framebuffer origin and encodes YUV420P. The first sample is at time zero. A capture failure, including window resize, aborts the session. |
| `BeginMP4RGB(path, width, height, fps)` | Takes an explicit even width and height. Uses the same filename, frame rate and session rules. The image size is independent of the window. |
| `WriteMP4RGBFrame(rgb)` | Consumes one top-down, tightly packed RGB8 NPL string of exactly `3 * width * height` bytes, including embedded zero bytes. A length error aborts the session. A write using the other input API is rejected and leaves the current session intact. |
| `EndMP4()` | Requires at least one frame. Flushes delayed packets and the MP4 trailer, closes and checks the output, then moves `.mp4.part` to `.mp4`. Output is silent H.264. |
| `CancelMP4()` | Discards the current session and cleans up its partial file. Call this on user cancellation, world unload or controller errors. |
| `GetMP4Error()` | Read immediately after a failed call. A failed second begin leaves the first session active. |

The engine file abstraction uses signed 32-bit seek offsets. Keep individual clips under 2 GiB. A process crash may leave a partial file. Choose a new name before restarting. Only the caller that successfully began a recording should finish or cancel it.

## Recording a sensor with NPL

Pass the exact camera string to both the consumer and the recorder. For a camera sampled every 100 ms, use 10 fps and one write per exposure. The resulting video is lossy. Keep original bytes or their hashes separately when testing numerical parity.

```lua
local function record(path,width,height,count,readAndConsume)
    assert(ParaMovie.BeginMP4RGB(path,width,height,10),ParaMovie.GetMP4Error())
    local ok,err=pcall(function()
        for i=1,count do
            local rgb=readAndConsume(i)
            assert(ParaMovie.WriteMP4RGBFrame(rgb),ParaMovie.GetMP4Error())
        end
        assert(ParaMovie.EndMP4(),ParaMovie.GetMP4Error())
    end)
    if not ok then ParaMovie.CancelMP4() error(err) end
end
```

The camera can also be a numerical simulation with its own renderer. The RGB path skips framebuffer readback, screen orientation conversion and UI compositing. It shares the desktop encoder, timestamps and atomic file finalization with the screen path.

## Reproduction

Run `script/apps/Aries/Creator/Game/Tasks/HandLab/test/RGBExportChecks.lua` in a desktop main state with MP4 enabled and call its exported `Run()`. It covers both directions of session mismatch, byte count errors, cancellation, empty input, binary strings and existing files. Decode the returned 130 × 82 sample. The first frame shows red above blue and the second shows green above black. Check for two frames at 10 fps. In a build without MP4, the new entry points return false.

The ParaWorld desktop example is `script/apps/Aries/Creator/Game/Tasks/HandLab/Film.lua`. Its `test/ExportChecks.lua` exercises invalid sizes and rates, wrong suffix, a second begin, empty session, cancellation, an existing file and four frames at a fixed physics tick. Decode the returned sample and check 640 × 360, 25 fps, 4 frames, 0.16 s. The complete HandLab demonstration produces 645 frames in 25.8 s. Verify timestamp `i/25` for every frame, including shot changes, and check that operator-only progress UI stays out of the file.

Implementation lives in [ParaScriptingMP4.cpp](../NPLRuntime/ParaEngine/ParaScriptBindings/ParaScriptingMP4.cpp), [ParaScripting5.cpp](../NPLRuntime/ParaEngine/ParaScriptBindings/ParaScripting5.cpp) and [ParaEngineAppBase.cpp](../NPLRuntime/ParaEngine/Core/ParaEngineAppBase.cpp).
