"""Matched courtyard runs. See tests/scene3d/README.md for dependencies."""
import argparse
import hashlib
import json
import math
import os
import platform
import statistics
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path
from unittest.mock import patch
from urllib.parse import urlencode
from urllib.request import urlopen

from playwright.sync_api import sync_playwright

from colorcheck import compare_color_paths

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/paracraft/release_qa"))
from paracraft_driver import ParacraftClient

VIEW = {"width": 1280, "height": 720}
FILM_VIEW = {"width": 1786, "height": 782}
GL = """() => {
    const canvas = [...document.querySelectorAll("canvas")].find(c=>c.getContext("webgl2"));
    const gl = canvas.getContext("webgl2");
    const info = gl.getExtension('WEBGL_debug_renderer_info');
    return [gl.drawingBufferWidth, gl.drawingBufferHeight,
        gl.getParameter(info ? info.UNMASKED_RENDERER_WEBGL : gl.RENDERER)];
}"""
BRIDGE = """code=>new Promise((resolve,reject)=>{
    const timer=setTimeout(()=>reject(Error("NPL timeout")),120000);
    EmscriptenInstance.ExecuteLuaCode(code,{},r=>{
        clearTimeout(timer);
        if(r.success) resolve(r.result);
        else reject(Error(JSON.stringify(r)));
    });
})"""
SETUP = """
NPL.load("(gl)script/test/TestScene3D.lua")
NPL.load("(gl)script/test/Scene3DCourtyard.lua")
ParaEngine.GetAttributeObject():SetField("ProfileUnlimitedFPS",true)
return TestScene3D.run()
"""
STATE = """
local function target(key)
    local t=ParaAsset.LoadTexture(key,key,0)
    return {t:GetWidth(), t:GetHeight()}
end
local m=GameLogic.GetShaderManager()
local f=m:GetFancyShader()
return {backend=ParaEngine.GetStats(0), preset=m:GetQualityPreset(),
    pointGrid=ParaTerrain.GetBlockAttributeObject():GetField("DeferredPointGrid",{0,0,0,0}),
    pointStats=ParaTerrain.GetBlockAttributeObject():GetField("DeferredPointStats",{0,0,0,0}),
    indirect=f.IndirectActive or false, compactBloom=f.CompactBloom or false,
    film=f.FilmEnabled or false, temporal=f.TemporalActive or false, volume=f.VolumeActive or false,
    bounce=f.BounceEnabled or false,
    directColor=f.directColor or false, bloom=f:HasBloomEffect(), deferred=m:IsDeferredShading(),
    shadowSize=target("_SMColorTexture_R32F"),
    depth=target("_DepthTexRT_R32F"), hdr=target("_ColorRT_HDR"),
    backing=ParaEngine.GetAttributeObject():GetField("WindowResolution",{0,0}),
    resolution=ParaEngine.GetAttributeObject():GetField("ScreenResolution",{0,0}),
    unlimited=ParaEngine.GetAttributeObject():GetField("ProfileUnlimitedFPS",false),
    stats=Scene3DCourtyard.scene:stats()}
"""


def summary(samples):
    return dict(p50=round(statistics.median(samples), 4),
                p95=round(sorted(samples)[math.ceil(.95 * len(samples))-1], 4))


def browser(pw, mode):
    return pw.chromium.launch(channel="chrome", headless=True, args=[
        "--enable-gpu", "--ignore-gpu-blocklist", "--use-angle=metal",
        "--disable-background-timer-throttling", "--disable-renderer-backgrounding",
    ] + (["--disable-frame-rate-limit", "--disable-gpu-vsync"] if mode!="paced" else []))


@contextmanager
def world(scripts):
    # A private flat world. Remove only the temporary directory we created.
    with tempfile.TemporaryDirectory(prefix="Scene3D_", dir=scripts / "worlds/DesignHouse") as path:
        d = Path(path)
        (d / "worldconfig.txt").write_text(
            "type = lattice\nTileSize = 533.333313\n([0-63],[0-63]) = %WORLD%/flat.txt\n")
        (d / "flat.txt").write_text("""Heightmapfile = _emptyworld/flat.raw
MainTextureFile = terrain/data/MainTexture.dds
CommonTextureFile = terrain/data/CommonTexture.dds
Size = 533.333313
ElevScale = 1.0
Swapvertical = 1
HighResRadius = 30
DetailThreshold = 50.000000
MaxBlockSize = 64
DetailTextureMatrixSize = 64
NumOfDetailTextures = 0
""")
        (d / "tag.xml").write_text('<pe:mcml><pe:world name="ReleaseQA" seed="ReleaseQA" '
                                   'world_generator="superflat" citizen_style="stylized"/></pe:mcml>')
        (d / "revision.xml").write_text("1")
        yield d.relative_to(scripts).as_posix() + "/"


# Diagnostic only. In uncapped headless Chrome, callbacks can outrun GPU completion
# by many frames. Both WebGL games submit instanced draws. One synchronous read
# at the end of that JS turn bounds the queue and includes readback overhead.
SYNC_GL="""() => {
    const gl=[...document.querySelectorAll("canvas")].find(c=>c.getContext("webgl2")).getContext("webgl2");
    const draw=gl.drawElementsInstanced.bind(gl), pixel=new Uint8Array(4);
    let scheduled=false;
    window.readbacks=0;
    window.readbackTimes=[];
    gl.drawElementsInstanced=function(...args) {
        if(!scheduled) {
            scheduled=true;
            queueMicrotask(()=>{
                scheduled=false;
                const begin=performance.now();
                const old=gl.getParameter(gl.READ_FRAMEBUFFER_BINDING);
                gl.bindFramebuffer(gl.READ_FRAMEBUFFER,null);
                gl.readPixels(0,0,1,1,gl.RGBA,gl.UNSIGNED_BYTE,pixel);
                gl.bindFramebuffer(gl.READ_FRAMEBUFFER,old);
                ++window.readbacks;
                window.readbackTimes.push(performance.now()-begin);
            });
        }
        return draw(...args);
    };
}"""


def checked_page(b, errors):
    page = b.new_page(viewport=VIEW, device_scale_factor=1)
    def inspect(msg):
        if any(k in msg.text for k in ("Shader Error", "Shader compilation failed",
                                       "GL_INVALID_", "INVALID_FRAMEBUFFER_OPERATION", "ERROR: 0:")):
            errors.append(msg.text[:500])
    page.on("console", inspect)
    page.on("pageerror", lambda e: errors.append(str(e)[:500]))
    return page


def scenarios(args, start):
    # Rebuild the scene for each control, including its camera. Counterbalance
    # warm caches and temperature drift by reversing the pair on even runs.
    for run in range(start, min(args.runs + 1, start + args.runs_per_launch)):
        for n in args.birds if run % 2 else reversed(args.birds):
            for actual in ((0, n) if run % 2 else (n, 0)):
                yield run, actual, n


def record(args, backend, run, count, layout, frames, state, filename="frames.jsonl"):
    assert not state.get("errors"), state
    assert len(frames) == args.frames and all(math.isfinite(x) and x >= 0 for x in frames)
    data = dict(run=run, backend=backend, count=count, layout=layout, frames=frames,
                state=state, **summary(frames))
    print(run, backend, count, layout, data["p50"], data["p95"], state.get("stats",{}), flush=True)
    with (args.out/filename).open("a") as stream:
        stream.write(json.dumps(data)+"\n")


def freeze(npl):
    # Idle and falling petals have periods 1.96 s and 5 s. Both repeat
    # every 245 s. A single explicit step avoids accumulating timing drift.
    npl("""local s=Scene3DCourtyard.scene
        s:pause(true):step(245+1-s:stats().time%245) return true""")
    time.sleep(.4)


def three(args, pw, run):
    with browser(pw, args.mode) as b:
        for run, count, layout in scenarios(args, run):
            errors = []
            page = checked_page(b, errors)
            page.set_viewport_size(args.view)
            mode = "&film" if args.film else ""
            page.goto(f"{args.reference}/tests/scene3d/?birds={count}&layout={layout}{mode}")
            page.wait_for_function("window.samples?.length>30", timeout=120000)
            gl = page.evaluate(GL)
            assert gl[:2] == args.size and "SwiftShader" not in gl[2], gl
            if args.mode=="sync":
                page.evaluate(SYNC_GL)
                page.wait_for_function("window.readbacks>=30")
                page.evaluate("window.readbackTimes.length=0")
            page.evaluate("window.samples.length=0")
            page.wait_for_function(f"window.samples.length>={args.frames}", timeout=120000)
            frames = page.evaluate(f"window.samples.slice(0,{args.frames})")
            state = dict(gl=gl, browser=b.version, calls=page.evaluate("window.calls"), errors=errors,
                         readbacks=page.evaluate("window.readbacks||0"))
            if args.mode=="sync":
                durations = page.evaluate(f"window.readbackTimes.slice(0,{args.frames})")
                assert len(durations) == args.frames
                state["readbackMs"] = summary(durations)
            if args.film:
                state.update(page.evaluate("window.filmStats"))
                assert state["birds"] == count and state["parts"] == 40*count + (31 if count else 0), state
            record(args, "three", run, count, layout, frames, state)
            if run == 1 and (count or args.film):
                if args.film:
                    page.evaluate("window.freezeFilm()")
                    page.wait_for_timeout(350)
                page.screenshot(path=str(args.out/f"three-{count or f'empty-{layout}'}.png"))
            page.close()


def match_backing_size(npl, width=1280, height=720):
    # macOS window dimensions are points. A Retina surface may have four
    # times as many pixels as the same nominal viewport in the browser.
    size = 'return ParaEngine.GetAttributeObject():GetField("WindowResolution",{0,0})'
    w,h = npl(size)
    if [w,h] != [width,height]:
        x,y = npl('return ParaEngine.GetAttributeObject():GetField("ScreenResolution",{0,0})')
        points_w,points_h = round(width*x/w),round(height*y/h)
        npl(f'ParaEngine.GetAttributeObject():SetField("ScreenResolution",{{{points_w},{points_h}}}) return true')
        for _ in range(50):
            time.sleep(.1)
            if npl(size)==[width,height]:
                return
        raise RuntimeError(f"Expected {width}x{height} drawable, got {npl(size)}")


def game(args, run, backend, npl, shot, extra, sync_page=None):
    if backend != "web":
        match_backing_size(npl, *args.size)
    checks = npl(SETUP.replace('FPS",true','FPS",false') if args.mode=="paced" else SETUP)
    assert checks >= (39 if args.film else 33), checks
    if args.film:
        npl('NPL.load("(gl)script/test/Scene3DLanterns.lua") return true')

    def indirect(full):
        flag = "true" if full else "nil"
        npl(f'GameLogic.GetShaderManager():GetFancyShader().FullResolutionIndirect={flag} return true')

    def measure(count, full, fixed=False):
        # Discard 30 full engine frames, including any lazy shader compilation.
        samples = args.frames+30
        if sync_page:
            sync_page.evaluate("window.readbackTimes.length=0")
        npl(f'ParaScene3D("capture",Scene3DCourtyard.scene.handle,{samples}) return true')
        deadline = time.monotonic()+120
        while time.monotonic()<deadline:
            time.sleep(.5)
            if npl('return #ParaScene3D("frames",Scene3DCourtyard.scene.handle)') == samples:
                break
        frames = npl('return ParaScene3D("frames",Scene3DCourtyard.scene.handle)')[30:]
        state = npl(STATE)
        state.update(extra)
        if sync_page:
            # The driver can poll after capture ends. These are turn-level
            # diagnostics, not GPU timestamps or a correction to frame times.
            durations = sync_page.evaluate(f"window.readbackTimes.slice(30,{samples})")
            assert len(durations) == args.frames
            state["readbackMs"] = summary(durations)
        state["checks"] = checks
        driver = "opengl" if backend=="web" else backend.split("-")[0]
        assert driver in state["backend"].lower(), state
        assert state["backing"] == args.size, state
        if args.require_direct:
            assert state["directColor"], state
        assert state["depth"] == state["hdr"] == args.size, state
        assert state["shadowSize"] == [2048,2048], state
        assert state["preset"] == (9 if args.film else 5) and state["deferred"] and state["bloom"], state
        assert state["unlimited"] == (args.mode != "paced"), state
        assert state["stats"]["instances"] >= count * 25, state
        if args.film:
            assert all(state[key] for key in ["film","temporal","volume","bounce"]), state
            reduced = not full
            assert state["indirect"] == reduced, state
            assert state["compactBloom"] == (reduced and driver == "metal"), state
            assert state["stats"]["instances"] >= 390+count*40, state
            if args.compare_lod or args.full_geometry:
                stats = state["stats"]
                assert stats["geometryLOD"] == (not fixed), stats
                assert stats["triangles"] and stats["shadowTriangles"], stats
                if fixed:
                    assert not stats["reduced"] and not stats["shadowReduced"], stats
                elif count:
                    assert stats["reduced"] and stats["shadowReduced"], stats
        return frames, state

    def geometry(fixed):
        npl('Scene3DCourtyard.scene:geometryLOD(%s) return true' % ("false" if fixed else "true"))

    def detail_control(run, count, layout):
        geometry(True)
        frames, state = measure(count, False, True)
        record(args, backend, run, count, layout, frames, state, "full-detail.jsonl")
        geometry(False)

    factory = "Scene3DLanterns.start(9," if args.film else "Scene3DCourtyard.start("
    for run, count, layout in scenarios(args, run):
        npl(f"""
            if Scene3DCourtyard.scene then
                Scene3DCourtyard.scene:dispose()
                Scene3DCourtyard.scene=nil
            end
            collectgarbage("collect")
            Scene3DCourtyard.scene={factory}{count},{layout})
            return Scene3DCourtyard.scene.nextId""")
        if args.film and run == 1 and not count and layout == args.birds[0]:
            time.sleep(1.5)
        # Alternate the order of the two lighting paths without changing
        # the renderer or camera. Time the control only on the empty set.
        paths = [args.full_indirect]
        if args.compare_indirect and not count:
            paths = [True,False] if run % 2 else [False,True]
        if args.full_geometry:
            geometry(True)
        if args.compare_lod and run % 2 == 0:
            detail_control(run, count, layout)
        for full in paths:
            if args.compare_indirect or args.full_indirect:
                indirect(full)
            frames, state = measure(count, full, args.full_geometry)
            record(args, backend, run, count, layout, frames, state,
                   "full-indirect.jsonl" if args.compare_indirect and full else "frames.jsonl")
        if args.compare_indirect and paths[-1]:
            indirect(False)
        if args.compare_lod and run % 2:
            detail_control(run, count, layout)
        if run == 1 and (count or args.film):
            if args.film:
                freeze(npl)
            name = f"{backend}-{count or f'empty-{layout}'}"
            shot(args.out/name)
            if args.compare_lod:
                geometry(True)
                time.sleep(.4)
                assert npl(STATE)["stats"]["reduced"] == 0
                shot(args.out/("detail-"+name))
                geometry(False)
                time.sleep(.4)
            if args.compare_indirect:
                indirect(True)
                time.sleep(.4)
                control = npl(STATE)
                assert control['film'] and not control['indirect'] and not control['compactBloom'], control
                shot(args.out/("full-"+name))
                indirect(False)


@contextmanager
def web_world(args, pw, view=VIEW):
    with world(args.scripts) as w, browser(pw, args.mode) as b:
        errors = []
        page = checked_page(b, errors)
        if view != VIEW:
            page.set_viewport_size(view)
        query = urlencode(dict(searchroot=str(args.scripts)+"/", searchpath="script/,"+w,
                               world=w, renderer="opengl"), safe="/:,")
        page.goto(args.web+"/npl/webparacraft/index.html?"+query,
                  wait_until="domcontentloaded", timeout=90000)
        page.wait_for_function("typeof EmscriptenInstance!=='undefined' && EmscriptenInstance.IsLoaded()",
                               timeout=100000)
        def npl(code):
            return page.evaluate(BRIDGE, code)
        for _ in range(60):
            if w in npl("return ParaWorld.GetWorldDirectory()"):
                break
            page.wait_for_timeout(1000)
        else:
            raise TimeoutError("QA world did not open")
        page.wait_for_timeout(2000)
        gl = page.evaluate(GL)
        yield page, npl, gl, b.version, errors
        gl_error = page.evaluate("""() => {
            const canvas=[...document.querySelectorAll('canvas')].find(c=>c.getContext('webgl2'));
            return canvas.getContext('webgl2').getError();
        }""")
        assert gl_error == 0 and not errors, (gl_error, errors)


def web(args, pw, run):
    with web_world(args, pw, args.view) as (page, npl, gl, version, errors):
        assert gl[:2]==args.size and "SwiftShader" not in gl[2], gl
        if args.mode=="sync":
            page.evaluate(SYNC_GL)
        game(args, run, "web", npl, lambda p: page.screenshot(path=str(p)+".png"),
             dict(browser=version, gl=gl, errors=errors), page if args.mode=="sync" else None)
        if args.mode=="sync":
            assert page.evaluate("window.readbacks") >= args.frames * sum(1 for _ in scenarios(args, run))
        if run == 1 and args.check_color:
            # This runs after the last timed pair in the browser.
            npl("""
                Scene3DCourtyard.scene:dispose()
                Scene3DCourtyard.scene=Scene3DCourtyard.start(12,12)
                return true
            """)
            page.wait_for_timeout(750)
            compare_color_paths(npl, lambda path: page.screenshot(path=str(path)), args.out, ".png")


def native(args, backend, run):
    d=args.out/f"{backend}-{run}-profile"
    d.mkdir()
    offscreen = backend == "metal-sync"
    if offscreen and args.mode != "sync":
        raise ValueError("metal-sync requires --mode sync")
    with patch.dict(os.environ, PE_METAL_OFFSCREEN_SYNC="1" if offscreen else "0"):
        client = ParacraftClient.launch_macos_qa(args.scripts, ROOT, d, args.port, "en", backend.split("-")[0])
    def capture(path):
        if args.film:
            # The QA preview endpoint limits image width. Keep the actual
            # backing pixels for the frame comparisons with WebGL.
            assert client.run_npl('return ParaMovie.TakeScreenShot("benchmark.png")')
            (d/"profile/benchmark.png").replace(path.with_suffix(".png"))
        else:
            client.save_screenshot_webp(path.with_suffix(".webp"), *args.size, 99)
    try:
        game(args, run, backend, lambda code: client.run_npl(code, timeout=120), capture, {})
    finally:
        client.close()
    if offscreen:
        log = (d/"native-console.log").read_text(errors="replace")
        assert f"Metal offscreen sync {args.size[0]}x{args.size[1]}" in log, "no Metal offscreen readback"


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts",type=Path,default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--reference",default="http://127.0.0.1:18319")
    parser.add_argument("--web",default="http://127.0.0.1:18318")
    parser.add_argument("--mode",choices=["paced","unlimited","sync"],default="paced")
    parser.add_argument("--port",type=int,default=18317)
    parser.add_argument("--backends",nargs="+",default=["three","web","metal","opengl"],
                        choices=["three","web","metal","metal-sync","opengl"])
    parser.add_argument("--check-color", action="store_true", help="compare Web direct/copy captures outside timing")
    parser.add_argument("--require-direct", action="store_true", help="reject fallback color copies")
    parser.add_argument("--runs-per-launch", type=int, default=1,
                        help="recreate each scene in the same process for this many rounds")
    parser.add_argument("--runs",type=int,default=5)
    parser.add_argument("--frames",type=int,default=90)
    parser.add_argument("--birds",nargs="+",type=int,default=[12,100,1000])
    parser.add_argument("--film",action="store_true",help="use Film 9 at 1786 × 782 with matching geometry")
    detail = parser.add_mutually_exclusive_group()
    detail.add_argument("--compare-lod", action="store_true", help="also time and capture the original meshes")
    detail.add_argument("--full-geometry", action="store_true", help="use the authored meshes at all distances")
    lighting = parser.add_mutually_exclusive_group()
    lighting.add_argument("--compare-indirect",action="store_true",help="measure the full-resolution lighting control in addition to the default")
    lighting.add_argument("--full-indirect",action="store_true",help="require full-resolution lighting throughout, including older builds")
    args=parser.parse_args()
    if (args.compare_indirect or args.full_indirect) and not args.film:
        parser.error("indirect lighting options require --film")
    if args.compare_lod and (not args.film or args.full_indirect):
        parser.error("--compare-lod requires --film with default lighting")
    args.view = FILM_VIEW if args.film else VIEW
    args.size = [args.view["width"],args.view["height"]]
    if args.film and (args.check_color or not set(args.birds) <= {12, 100, 1000}):
        parser.error("Film compares 12, 100 or 1000 birds. --check-color uses the preset 5 courtyard.")
    if min(args.runs, args.runs_per_launch, args.frames, *args.birds) < 1:
        parser.error("rounds, frames and bird counts must be positive")
    args.out=args.out.resolve()
    args.out.mkdir(parents=True)
    args.scripts=args.scripts.resolve()
    def head(repo):
        return subprocess.check_output(["git","rev-parse","HEAD"],cwd=repo,text=True).strip()
    files=[ROOT/"build/mac/bin/Paracraft.app/Contents/MacOS/Paracraft",
           args.scripts/"script/test/Scene3DCourtyard.lua",
           args.scripts/"script/ide/System/Scene/Scene3D/Geometry.lua",
           args.scripts/"script/apps/Aries/Creator/Game/Shaders/FancyPostProcessing.lua",
           ROOT/"tests/scene3d/courtyard.js", ROOT/"tests/scene3d/instancing.js", Path(__file__)]
    if args.film:
        files += [ROOT/"build/scene3d/film"/f"{count}.json" for count in [0]+args.birds]
        files += [ROOT/"tests/scene3d/export_film.py",ROOT/"tests/scene3d/index.html",
                  args.scripts/"script/test/Scene3DLanterns.lua", ROOT/"tests/scene3d/film.js",
                  ROOT/"tests/scene3d/film_shaders.js", args.scripts/"script/ide/System/Scene/Scene3D/Scene3D.lua"]
    hashes = {f.name:hashlib.sha256(f.read_bytes()).hexdigest() for f in files if f.exists()}
    if "web" in args.backends:
        # Record the bytes actually served, including an explicitly staged baseline.
        for suffix in ("wasm", "js"):
            name = f"ParaCraftSingleThread.{suffix}"
            with urlopen(args.web+"/npl/webparacraft/auto_generate_files/"+name, timeout=30) as response:
                hashes[name] = hashlib.sha256(response.read()).hexdigest()
    (args.out/"metadata.json").write_text(json.dumps(dict(os=platform.platform(),
        args=vars(args),engine=head(ROOT),scripts=head(args.scripts),
        hashes=hashes),
        default=str,indent=2))
    with sync_playwright() as pw:
        for batch, run in enumerate(range(1, args.runs+1, args.runs_per_launch)):
            for backend in (args.backends if batch % 2 == 0 else reversed(args.backends)):
                if backend=="three":
                    three(args,pw,run)
                elif backend=="web":
                    web(args,pw,run)
                else:
                    native(args,backend,run)


if __name__ == "__main__":
    main()
