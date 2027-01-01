"""Time a normal Web block world without any Scene3D geometry."""
import argparse
import hashlib
import json
import statistics
import time
from pathlib import Path
from urllib.request import urlopen

from PIL import Image, ImageChops, ImageStat
from playwright.sync_api import sync_playwright

from benchmark import ROOT, SYNC_GL, VIEW, summary, web_world

# Use only the native timer on an empty scene. The player, surrounding
# terrain, block wall and HUD render through their normal world paths.
SETUP = """
NPL.load("(gl)script/ide/System/Scene/Scene3D/Scene3D.lua")
local x,y,z=GameLogic.GetPlayer():GetPosition()
local t=commonlib.gettable("WorldCostQA")
t.clock=System.Scene.Scene3D.create({origin={x,y,z}})
local b=commonlib.gettable("MyCompany.Aries.Game.BlockEngine")
local bx,by,bz=GameLogic.GetPlayer():GetBlockPos()
for i=2,5 do
    for j=0,i-1 do b:SetBlock(bx+i,by+j,bz-2,1,0,0) end
end
GameLogic.GetShaderManager():ApplyQualityPreset(9)
GameLogic.GetSim():SetTimeOfDayStd(.34)
ParaCamera.GetAttributeObject():SetField("FieldOfView",.88)
ParaCamera.SetEyePos(8,.29,1.19)
ParaEngine.GetAttributeObject():SetField("ProfileUnlimitedFPS",true)
return b:GetBlockId(bx+5,by+3,bz-2)
"""
STATE = """
local m=GameLogic.GetShaderManager()
local f=m:GetFancyShader()
return {quality=m:GetQualityPreset(), film=f.FilmEnabled, indirect=f.IndirectActive,
        temporal=f.TemporalActive, stats=WorldCostQA.clock:stats()}
"""
TIMER = 'WorldCostQA.clock.handle'


def submissions(page):
    # Instrument separate frames only. A wrapper around a hot WebGL call
    # changes its cost. Use the same readback fence as the timing pass.
    page.evaluate("""() => {
        const gl = [...document.querySelectorAll("canvas")].find(c=>c.getContext("webgl2")).getContext("webgl2");
        const counts = {}, original = {};
        for (const key of ["bindBuffer", "vertexAttribPointer", "framebufferTexture2D", "drawBuffers",
                           "drawElements", "drawArrays", "drawElementsInstanced", "drawArraysInstanced"]) {
            counts[key] = 0;
            original[key] = gl[key];
            gl[key] = function(...args) {
                ++counts[key];
                return original[key].apply(this, args);
            };
        }
        window.firstRead = window.readbacks;
        window.finishCounts = () => {
            const frames = window.readbacks - window.firstRead;
            for (const key of Object.keys(counts)) {
                gl[key] = original[key];
                counts[key] /= frames;
            }
            return counts;
        };
    }""")
    page.wait_for_function("window.readbacks >= window.firstRead + 60")
    return page.evaluate("window.finishCounts()")


def run(args, pw, name):
    with urlopen(args.web+"/npl/webparacraft/auto_generate_files/ParaCraftSingleThread.wasm",timeout=30) as f:
        wasm = hashlib.sha256(f.read()).hexdigest()
    records = []
    with web_world(args, pw, VIEW) as (page,npl,gl,browser,errors):
        assert gl[:2] == [VIEW["width"],VIEW["height"]] and "SwiftShader" not in gl[2]
        # The normal terrain uses indexed draws without instancing.
        page.evaluate(SYNC_GL.replace("drawElementsInstanced","drawElements"))
        assert npl(SETUP) == 1
        page.wait_for_function("window.readbacks>180",timeout=90000)
        time.sleep(1)
        for i in range(args.runs):
            n = args.frames+30
            start = page.evaluate("window.readbacks")
            npl(f'ParaScene3D("capture",{TIMER},{n}) return true')
            deadline = time.monotonic()+60
            while time.monotonic() < deadline:
                time.sleep(.3)
                if npl(f'return #ParaScene3D("frames",{TIMER})') == n:
                    break
            frames = npl(f'return ParaScene3D("frames",{TIMER})')[30:]
            assert len(frames) == args.frames and page.evaluate("window.readbacks")-start >= args.frames
            state = npl(STATE)
            assert state["stats"]["draws"] == state["stats"]["instances"] == 0
            assert state["quality"] == 9 and state["film"] and state["indirect"] and state["temporal"]
            records.append(dict(round=i+1, frames=frames, state=state, **summary(frames)))
            print(name, i+1, summary(frames), flush=True)
        page.screenshot(path=str(args.out/(name+".png")))
        calls = submissions(page)
        print(name, "WebGL calls per frame", calls)
        assert not errors, errors
    result = dict(browser=browser, gl=gl, wasm=wasm, records=records, calls=calls)
    (args.out/(name+".json")).write_text(json.dumps(result, indent=2)+"\n")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts", type=Path, default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--web", default="http://127.0.0.1:18318")
    parser.add_argument("--baseline", default="http://127.0.0.1:18320")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--frames", type=int, default=180)
    args = parser.parse_args()
    args.mode = "sync"
    args.scripts = args.scripts.resolve()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True)
    current = args.web
    with sync_playwright() as pw:
        args.web = args.baseline
        before = run(args,pw,"before")
        args.web = current
        after = run(args,pw,"after")
    assert before["gl"] == after["gl"] and before["browser"] == after["browser"]
    assert before["wasm"] != after["wasm"]
    with Image.open(args.out/"before.png") as a, Image.open(args.out/"after.png") as b:
        assert a.size == b.size == (VIEW["width"], VIEW["height"])
        assert min(max(ImageStat.Stat(im.convert("RGB")).stddev) for im in (a,b)) > 10
        error = ImageStat.Stat(ImageChops.difference(a.convert("RGB"),b.convert("RGB"))).mean
    mae = sum(error)/3
    print("RGB channel MAE", mae)
    lines = ["# Web block world with the player and HUD", "",
             f"Film 9 at 1280 × 720 in Chrome {after['browser']}. "
             f"Each build ran {args.runs} rounds of {args.frames} timed frames. "
             "Scene3D supplied the timer and issued zero draws. "
             "Intervals include a one-pixel synchronous readback.", "",
             "| Build | WASM SHA-256 prefix | p50 in ms [range] | p95 in ms [range] |",
             "|---|---|---:|---:|"]
    for label,result in (("before",before), ("after",after)):
        cells = []
        for metric in ("p50","p95"):
            samples = [r[metric] for r in result["records"]]
            cells.append(f"{statistics.median(samples):.2f} [{min(samples):.2f}, {max(samples):.2f}]")
        lines.append(f"| [{label}]({label}.png) | `{result['wasm'][:12]}` | " + " | ".join(cells)+" |")
    lines.extend(["", f"The mean absolute RGB difference is {mae:.3f} per 8-bit channel. "
                  "Idle animation and the HUD can change between captures.", "",
                  "WebGL calls per frame were counted after timing.", "",
                  "| WebGL call | Before | After |", "|---|---:|---:|"])
    for name,value in before["calls"].items():
        lines.append(f"| `{name}` | {value:.1f} | {after['calls'][name]:.1f} |")
    (args.out/"report.md").write_text("\n".join(lines)+"\n")
    for metric in ("p50","p95"):
        print(metric, *[statistics.median(r[metric] for r in result["records"]) for result in (before,after)])


if __name__ == "__main__":
    main()
