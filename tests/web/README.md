# Browser tests

## Mouse input

Serve the [local WebAssembly build](../../docs/web-dev-workflow.md) and run
the following commands with Python Playwright and Chromium. Use a plain
world with the default camera and no modal dialogs.

```powershell
$url = "http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&world=worlds/MyWorlds/flatgrassland/"
python tests/web/test_mouse_drag.py $url
python tests/web/test_mouse_drag.py $url --half-rate
python tests/web/test_mouse_drag.py "$url&renderer=opengl&lowLatency=1"
```

Each isolated right drag should rotate the camera for one frame. Dispatching
the press and first move in one task should yield the same angle as a press
followed by a move on a later frame. The test
also measures time from DOM mousemove dispatch to a ParaUI callback in NPL.
This excludes hardware, browser input scheduling and display latency.
The half-rate run skips every second animation callback to simulate slower
rendering. It checks for repeated movement without imposing a timing limit.

The last command requests a desynchronized WebGL 2 canvas on engines with
buffered presentation. A direct clear can briefly show the fog color.
The engine draws the scene and UI offscreen and blits the completed frame
to the canvas. When the browser accepts the hint, the test checks for
final blits and rejects color clears on the visible canvas during drags.
For a visual comparison, drag continuously and resize the window, then
repeat with only `&renderer=opengl` for standard WebGL.

## WebGPU frame pacing

Run the following against the same plain world in a WebGPU-enabled browser.

```powershell
python tests/web/test_webgpu_pacing.py "$url&renderer=webgpu" --executable "$env:LOCALAPPDATA/Google/Chrome/Bin/chrome.exe"
```

The test delays queue completion notifications and checks that no more than
two frames accumulate while a right drag still changes the camera. It verifies
recovery both on completion and after a lost notification. For timing tests,
measure queue submissions separately from animation callbacks. A callback can
process input without presenting a new frame.

## Paracraft shader presets

Serve the local [WebAssembly build](../../docs/web-dev-workflow.md) and open Project 530 through Python Playwright. With Chromium installed for Playwright, run the following from the repository root.

```powershell
$url = "http://127.0.0.1:8088/npl/webparacraft/index.html?searchroot=C:/lxzsrc/ParaEngine/ParaWorld/&searchpath=script/&pid=530"
python tests/web/test_shader_presets.py $url --renderer webgl2 --captures build/paracraft-qa/webgl2
python tests/web/test_shader_presets.py $url --renderer webgl2 --without-float-blend --captures build/paracraft-qa/half
python tests/web/test_shader_presets.py $url --renderer webgpu --captures build/paracraft-qa/webgpu
```

Each run checks the selected backend and reads the active preset from NPL (Neural Parallel Language). The test visits levels 1–11, checks that unsupported requests keep the prior selection, resizes with exposure and temporal filtering active, checks their overrides, then switches to level 0 and back to 1. It expects a build that supports level 9. The WebGPU run also checks for rejected command buffers when switching between full-size, quarter-size and one-pixel render targets.

The second WebGL2 run simulates a browser without `EXT_float_blend` and checks that the engine creates a half-float render target. Inspect the character in the middle of the level 9 screenshot (`08.jpg`). If only the shadow appears, check blending support on all active color attachments, including the depth channel. The simulation exercises format selection. Confirm the visible result on a device lacking the extension.

## Haqi

The launcher, terrain regression, and usage guide are in [tests/haqi](../haqi/README.md).

## WebGL2 distant terrain frame timing

Inject [distant_frame_profile.js](distant_frame_profile.js) into an already loaded
test page. Use a foreground tab, normal browser pacing (`ProfileUnlimitedFPS=false`)
and a 1280 × 720 drawing buffer. For the ridge test, use the disposable
`DistantPhase1DepthImpostors` world, 64/1536 blocks and shader 1. Confirm path 3,
10,000 resident cards and two batches before collecting the warm run.

```python
page.add_script_tag(path="tests/web/distant_frame_profile.js")
page.evaluate("() => DistantFrameProfile.start({durationMs:60000, slowMs:73})")
page.wait_for_function("!DistantFrameProfile.running", polling=500, timeout=90000)
report = page.evaluate("() => DistantFrameProfile.stop()")
for f in report["frames"]:
    if f["foreground"] and f["slow"]:
        print(f["startMs"], f["intervalMs"], f["rafIntervalMs"], f.get("events", []))
```

The sampler stores callbacks locally. `stop()` can end the capture early. Each
window runs from one callback's arrival to the next, in page `performance.now()`
milliseconds. The first callback establishes the baseline. `rafIntervalMs`
compares browser frame timestamps and `callbackLagMs` measures the gap between
the current timestamp and actual callback entry. Intervals spanning a visibility
change are flagged in `foreground`. The timer includes startup and final partial
intervals, which do not create frame records.

Each frame's optional `events` array references `report.events` by zero-based
`index`. `overlapMs` clips each entry to that frame. A long task and a long
animation frame can include the same work. Inspect their time ranges separately.
The browser may omit shorter tasks or deliver a final entry after shutdown.
Use a browser performance recording for unexplained gaps.

### Optional GPU and NPL data

Wrap a known synchronous submission with
`DistantFrameProfile.measureGPU(gl, () => draw())` to use
`EXT_disjoint_timer_query_webgl2`. The tool polls on subsequent frames and
discards pending or disjoint results at shutdown. Avoid concurrent timing
consumers on that context. Existing queries can instead be supplied to
`stop({gpu: [{atMs, gpuMs}]})` with their submission time. No WebGL calls
are intercepted. GPU work is attributed to the interval containing submission.

On the single-thread Web build, load the
[NPL fixture](../../NPLRuntime/tests/test_distant_impostors.lua) and its camera
fixtures in the test world first. Allow a few extra seconds around the NPL run.
Pass the generated token as the optional last argument of `Measure` or `Sweep`.
This example runs in the page with the sampler installed.

```js
const capture = DistantFrameProfile.start({durationMs: 65000, nplMarker: true});
const token = capture.nplToken;
if (!token) {
    DistantFrameProfile.stop();
    throw Error(capture.unsupported.join(", "));
}
const runNPL = code => new Promise((resolve, reject) =>
    EmscriptenInstance.ExecuteLuaCode(code, {}, reply =>
        reply.success ? resolve(reply.result) : reject(Error(reply.result))));
const sample = await runNPL(`return DistantImpostorQA.Measure("web-${token}",60000,false,"${token}")`);
while (DistantFrameProfile.running) await new Promise(resolve => setTimeout(resolve, 500));
const csv = await runNPL(`local f=ParaIO.open("${sample.file}","r")
    assert(f:IsValid(),"measurement has not finished")
    local data=f:GetText(0,-1)
    f:close()
    return data`);
const report = DistantFrameProfile.stop({npl: {csv}});
```

The first valid NPL callback sends one synchronous message to the page.
`stop().nplFirstMs` records its arrival in `performance.now()` milliseconds.
Allow for the NPL clock's millisecond resolution. The sampler ignores duplicate
and stale tokens and releases its listener on timeout or manual stop.
Without a token the fixture sends no messages. If the Web bridge is unavailable,
`start()` lists the marker in `unsupported`. If the requested marker never
arrives, `stop().nplFirstMs` is null. `stop({npl: {csv}})` requires a marker
or an independently measured `npl.firstMs`. You can call `stop()` again with
additional data before the next `start()`.

Frame arrays `npl` and `gpu` index the corresponding top-level tables. The NPL
interval midpoint chooses the browser window. If only the command send time
is known, keep the two traces separate until a shared timing marker is available.
`nplGaps` counts discontinuities over 1 ms. Review `outside` for samples beyond
the complete intervals, `unsupported` for missing APIs and `dropped` for lost or
invalid samples. The defaults cap capture at 20,000 intervals and 4,096
performance entries. Override `maxFrames` and `maxEvents` in `start()` for longer runs.

Run `node --test tests/web/test_distant_frame_profile.js` for deterministic
timing, visibility, correlation and resource cleanup checks using simulated APIs.

### Deferred light budgets

Open Project 530 in a fresh WebGL2 session with the local build. Once the world has loaded,
evaluate `tests/web/test_deferred_lights.js` as a script and await the returned promise.
With Python Playwright use `page.evaluate(Path("tests/web/test_deferred_lights.js").read_text())`.
The test places 1,024 temporary NPL lights, checks draw counts for sparse and crowded views,
then checks daylight and an empty light list. It removes the lights and restores WebGL methods.
Use a disposable tab since the test also moves the camera and changes the shader and time.
For performance measurements use a separate session without the draw counters.
