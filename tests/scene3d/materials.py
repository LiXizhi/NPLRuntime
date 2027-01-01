"""Verify the Scene3D Film showcase and two emissive color channels in an isolated world."""
import argparse
import json
import time
from pathlib import Path

from PIL import Image, ImageStat
from playwright.sync_api import sync_playwright

from benchmark import ParacraftClient, ROOT, SETUP, STATE, match_backing_size, web_world

SIZE = [1786, 782]
START = """
NPL.load("(gl)script/test/Scene3DLanterns.lua")
Scene3DCourtyard.scene=Scene3DLanterns.start(9)
return Scene3DCourtyard.scene.hero.state
"""
TAP = """
local s=Scene3DCourtyard.scene
local hit=System.Scene.Scene3D.pick(893,391,90)
assert(hit and hit.group==s.hero)
hit.group.click(hit)
return s.hero.state
"""
# Same geometry, same black base for the two emitters. A BGRA conversion
# on a float instance attribute swaps them, even if base colors look fine.
SWATCHES = """
Scene3DCourtyard.scene:dispose()
local s=System.Scene.Scene3D.create({origin={GameLogic.GetPlayer():GetPosition()}})
Scene3DCourtyard.scene=s
s:environment("#c2d5ff","#ad7d76",.39)
s:pointLight(3,5,3,"#ffe8db",8,2.7):pointLight(-3,4,2,"#a4d7ff",6,1.6,4)
s:box(35,.1,24,s:physical{color="#534347",reflection=.42,roughness=.38})
s:box(35,12,.1,s:physical{color="#44354e"}):position(0,4,-3)
local finishes={
    {color=0,emissive="#ff0000",emissiveIntensity=1.25},
    {color="#efaa55",metalness=1,roughness=.19},
    {color="#469e99",clearcoat=1,roughness=.27},
    {color="#469e99",roughness=.92},
    {color="#469e99",roughness=.92,sheen=1},
    {color="#232138",roughness=.18,clearcoat=1},
    {color=0,emissive="#0000ff",emissiveIntensity=1.25},
}
for i,m in ipairs(finishes) do
    s:sphere(.94,s:physical(m),{segments=48,rings=32}):position((4-i)*2.12,1,0)
end
s:flush()
return true
"""


def swatches(path):
    with Image.open(path) as image:
        w,h = image.size
        def patch(x):
            area = (round(w*(x-.04)), round(h*.50), round(w*(x+.04)), round(h*.66))
            return ImageStat.Stat(image.crop(area))
        def rgb(x):
            return [round(v) for v in patch(x).mean[:3]]
        left,right = rgb(.11),rgb(.89)
        assert left[0] > max(left[1:])+75 and right[2] > max(right[:2])+75, (left,right)
        # The three teal spheres have the same base pigment. Check the
        # bright highlight of glossy paint and the softer falloff of sheen.
        glossy, matte, down = patch(.37), patch(.50), patch(.63)
        assert glossy.extrema[0][1] > matte.extrema[0][1]+60, (glossy.extrema, matte.extrema)
        assert down.mean[1] > matte.mean[1]+3, (down.mean, matte.mean)
        return [left,right]


def record_flight(client, path):
    # Step native tracks at video time, independently of screenshot latency.
    client.run_npl("Scene3DCourtyard.scene:pause(true) return true")
    def animate(i):
        client.run_npl(f"""
            local s=Scene3DCourtyard.scene
            if {i}==34 or {i}==94 then s.hero:send("tap") end
            s:step(1/24)
            ParaCamera.SetEyePos(8.5,.215,math.pi/2+.045*math.sin({i}*math.pi/72))
            return true
        """)
        time.sleep(.045)
    try:
        client.record_sequence_mp4(path,144,24,0,animate,*SIZE)
    finally:
        client.run_npl("ParaCamera.SetEyePos(8.5,.215,math.pi/2) Scene3DCourtyard.scene:pause(false) return true")


def check(npl, save, name, out, suffix, movie_client=None):
    checks = npl(SETUP.replace('FPS",true','FPS",false'))
    assert checks >= 39, checks
    assert npl(START) == "idle"
    time.sleep(3)
    state = npl(STATE)
    assert ("opengl" if name == "web" else name) in state["backend"].lower(), state
    assert state["preset"] == 9 and state["bloom"] and state["deferred"], state
    assert state["backing"] == state["depth"] == state["hdr"] == SIZE, state
    assert state["stats"]["instances"] > 800, state
    assert npl("local f=GameLogic.GetShaderManager():GetFancyShader() return f.FilmEnabled and f.TemporalActive")
    save(out / (name+suffix))
    if movie_client:
        record_flight(movie_client, out / (name+".mp4"))
    assert npl(TAP) == "fly"
    time.sleep(.6)
    save(out / (name+"-flight"+suffix))
    assert npl('local h=Scene3DCourtyard.scene.hero h:send("tap") return h.state') == "idle"
    # Recreate the deferred targets while a previously sampled texture
    # can still occupy a sampler slot in the next shadow pass.
    for preset in (5, 9, 5, 9):
        npl(f"GameLogic.GetShaderManager():ApplyQualityPreset({preset}) return true")
        time.sleep(.7)
        switched = npl(STATE)
        assert switched["preset"] == preset and switched["stats"]["instances"] > 800, switched
    assert npl(SWATCHES)
    time.sleep(1.5)
    sample = out / (name+"-finishes"+suffix)
    save(sample)
    stats = npl(STATE)["stats"]
    assert stats["instances"] == 9 and 0 < stats["draws"] <= 6, stats
    state.update(checks=checks, samples=swatches(sample), sampleStats=stats)
    print(name, state, flush=True)
    (out / (name+".json")).write_text(json.dumps(state, indent=2)+"\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts",type=Path,default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--port",type=int,default=18317)
    parser.add_argument("--movie",action="store_true",help="record a six-second clip on each Mac backend")
    parser.add_argument("--web",default="http://127.0.0.1:18318")
    parser.add_argument("--backends",nargs="+",default=["metal","opengl","web"],
                        choices=["metal","opengl","web"])
    args = parser.parse_args()
    args.mode = "paced"
    args.scripts = args.scripts.resolve()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True)
    for name in args.backends:
        if name == "web":
            with sync_playwright() as pw, web_world(args, pw, dict(zip(("width","height"), SIZE))) as web:
                page, npl, gl, version, _ = web
                assert gl[:2] == SIZE and "SwiftShader" not in gl[2], gl
                print(version,gl,flush=True)
                check(npl, lambda path: page.screenshot(path=str(path)), name, args.out, ".png")
        else:
            profile = args.out/(name+"-profile")
            profile.mkdir()
            client = ParacraftClient.launch_macos_qa(args.scripts, ROOT, profile, args.port, "en", name)
            try:
                match_backing_size(client.run_npl, *SIZE)
                check(lambda code: client.run_npl(code,timeout=120),
                      lambda path: client.save_screenshot_webp(path,*SIZE,99), name, args.out, ".webp",
                      client if args.movie else None)
            finally:
                client.close()


if __name__ == "__main__":
    main()
