"""Exercise geometry selection and mixed world rendering inside disposable Paracraft worlds."""
import argparse
import json
import time
from pathlib import Path

from PIL import Image, ImageChops, ImageStat
from playwright.sync_api import sync_playwright

from benchmark import ROOT, ParacraftClient, match_backing_size, web_world
from verify import WALL

VIEW = dict(width=1280, height=720)
CREATE = """
NPL.load("(gl)script/ide/System/Scene/Scene3D/Scene3D.lua")
commonlib.gettable("Scene3DDetailQA")
local x,y,z=GameLogic.GetPlayer():GetPosition()
GameLogic.GetPlayer():SetVisible(false)
GameLogic.GetShaderManager():ApplyQualityPreset(9)
GameLogic.GetSim():SetTimeOfDayStd(.28)
ParaCamera.GetAttributeObject():SetField("EnableBlockCollision",false)
ParaCamera.GetAttributeObject():SetField("FieldOfView",.83)
local s=System.Scene.Scene3D.create({origin={x,y+1.3,z},unit=1,geometryLOD=false})
Scene3DDetailQA.scene=s
local color=s:physical{color="#418fc9",clearcoat=.65}
local g=s:sphereGeometry(.4,{segments=32,rings=16})
local fixed=s:sphereGeometry(.4,{segments=32,rings=16,geometryLOD=false})
assert(g~=fixed and g.triangles==fixed.triangles)
s:mesh(g,color):name("center")
s:mesh(fixed,color):position(-1,0,0)
s:mesh(g,s:material{color="#fffacc",opacity=.5}):position(1,0,0)
s:mesh(g,color):position(-2,0,0):scale(-1,1,1)
s:ellipsoid(.32,.42,.23,color,{segments=8}):position(2,0,0)
s:flush()
ParaCamera.SetEyePos(16,.12,math.pi/2)
return true
"""
QUERY = """
local s=Scene3DDetailQA.scene
local hit=s:raycast({0,0,3},{0,0,-1},6)
assert(hit and hit.part==s:find("center") and math.abs(hit.distance-2.6)<.002)
return s:stats()
"""

# An uncommon, deliberately unlisted tessellation must keep its original
# topology and share a single draw across different sizes and finishes.
CLOSE_UP = """
local x,y,z=GameLogic.GetPlayer():GetPosition()
local s=System.Scene.Scene3D.create({origin={x,y+1.4,z}})
Scene3DDetailQA.scene=s
for i=-3,3 do
    local m=s:physical{color=i%2==0 and "#db6439" or "#19a7bc",
        roughness=.45+i*.1,metalness=.65,castShadow=false}
    s:ellipsoid(.23,.38+i*.04,.17,m,{segments=23,rings=13}):position(.57*i,0,0):rotation(.2,.45,.17*i)
end
s:flush()
ParaCamera.SetEyePos(3.8,.12,math.pi/2)
return true
"""


# A second arbitrary-size scene uses a different scale, nested transforms,
# animated groups, two material models, and objects with unchanged topology.
MOBILE = """
local x,y,z=GameLogic.GetPlayer():GetPosition()
local s=System.Scene.Scene3D.create({origin={x,y+1.6,z},unit=.72})
Scene3DDetailQA.scene=s
local group=s:group():rotation(.14,.27,.08):scale(1.2,.82,.8)
local metal=s:physical{color="#e4a84a",metalness=.73,roughness=.28}
local blue=s:physical{color="#2793d8",clearcoat=.94,roughness=.21}
local red=s:material{color="#d34b29"}
for j=-5,5 do
    local row=group:group():position(0,j*.36,0)
    row:box(7.2,.016,.016,metal)
    for i=-8,8 do
        local t=(i+8)*.32+j*.5
        local item=row:group():position(i*.42,0,math.cos(t)*.68):rotation(t,.36,t*.53)
        local radius=.085+.035*math.sin(t)
        item:ellipsoid(radius,.13,.095,(i+j)%2==0 and blue or red,{segments=32,rings=16})
    end
    row:clip("swing",{duration=3,loop=true,tracks={ry={-.17,.2,-.17}}})
    row:play("swing",{phase=(j+5)/11})
end
s:cylinder(.08,3,metal):position(-4,0,0)
s:cone(.4,.8,red):position(4,0,0)
s:lathe({{.21,-.4},{.28,0},{.12,.4}},metal):position(-4.5,0,0)
s:flush()
ParaCamera.SetEyePos(11,.09,math.pi/2)
return true
"""


def check(npl, save, out, backend):
    def state(action):
        npl(action+" return true")
        time.sleep(.6)
        result = npl(QUERY)
        print(backend, action, result, flush=True)
        return result

    def shot(name):
        path = out/f"{backend}-{name}.png"
        save(path)
        with Image.open(path) as src:
            im = src.convert("RGB")
        # The backbuffer can contain UI masks in alpha, including zero for sky.
        # Use its displayed colors for both previews and pixel checks.
        im.save(path)
        assert max(ImageStat.Stat(im).stddev) > 10
        return im

    def compare(name):
        npl("Scene3DDetailQA.scene:pause(true):step(.1) return true")
        time.sleep(.5)
        auto = npl("return Scene3DDetailQA.scene:stats()")
        auto_image = shot(name)
        npl("Scene3DDetailQA.scene:geometryLOD(false) return true")
        time.sleep(.5)
        original = npl("return Scene3DDetailQA.scene:stats()")
        full_image = shot(name+"-original")
        error = sum(ImageStat.Stat(ImageChops.difference(auto_image,full_image)).mean)/3
        print(backend, name, auto, original, "channel MAE", error, flush=True)
        assert error < 1
        npl("Scene3DDetailQA.scene:dispose() return true")
        return auto, original, error

    assert npl(CREATE)
    time.sleep(1.5)
    fixed = state("")
    assert not fixed["geometryLOD"] and fixed["reduced"] == 0 and fixed["instances"] == 5
    far = state("Scene3DDetailQA.scene:geometryLOD(true)")
    assert far["reduced"] == 1 and far["triangles"] < fixed["triangles"]
    shot("far")
    close = state("ParaCamera.SetEyePos(3,.12,math.pi/2)")
    assert close["reduced"] == 0
    shot("near")

    # Locate the first switch with a short dolly. Reverse one step and
    # check the same camera position keeps its new mesh instead of popping.
    distance = 6.0
    while distance < 16:
        npl(f"ParaCamera.SetEyePos({distance},.12,math.pi/2) return true")
        time.sleep(.25)
        sample = npl(QUERY)
        if sample["reduced"]:
            break
        distance *= 1.06
    assert 6 < distance < 16, distance
    reverse = state(f"ParaCamera.SetEyePos({distance/1.06},.12,math.pi/2)")
    assert reverse["triangles"] == sample["triangles"] < close["triangles"]
    again = state("ParaCamera.SetEyePos(16,.12,math.pi/2)")
    assert again["triangles"] == far["triangles"]
    restored = state("Scene3DDetailQA.scene:geometryLOD(false)")
    assert restored["triangles"] == fixed["triangles"] and restored["shadowReduced"] == 0
    npl("Scene3DDetailQA.scene:geometryLOD(true) return true")
    for preset in (1, 5, 9):
        mixed = state(f"GameLogic.GetShaderManager():ApplyQualityPreset({preset})")
        assert mixed["reduced"] == 1 and mixed["instances"] == 5
        open_view = shot(f"preset-{preset}")
        assert npl(WALL % 1) == 1
        time.sleep(.6)
        wall = shot(f"wall-{preset}")
        assert sum(ImageStat.Stat(ImageChops.difference(open_view, wall)).mean) > 3
        assert npl(WALL % 0) == 0
    npl("Scene3DDetailQA.scene:dispose() return true")
    assert npl(CLOSE_UP)
    batched, separate, close_error = compare("batch")
    assert batched["instances"] == separate["instances"] == 7
    assert batched["triangles"] == separate["triangles"] == 7*2*23*12
    assert batched["draws"] == 1 and separate["draws"] == 7
    assert batched["reduced"] == batched["shadowTriangles"] == 0
    assert npl(MOBILE)
    time.sleep(1)
    mobile, original, error = compare("mobile")
    assert mobile["instances"] == original["instances"] == 201, (mobile,original)
    assert mobile["reduced"] == 187 and original["reduced"] == 0, (mobile,original)
    assert mobile["triangles"] < original["triangles"] and mobile["shadowTriangles"] < original["shadowTriangles"]
    npl("GameLogic.GetPlayer():SetVisible(true) return true")
    time.sleep(.6)
    shot("world")
    (out/f"{backend}.json").write_text(json.dumps(dict(fixed=fixed, far=far, close=close, again=again,
                                                         switch_distance=distance, reverse=reverse,
                                                         restored=restored, batched=batched, separate=separate,
                                                         close_mae=close_error, mobile=mobile, original=original, mae=error), indent=2)+"\n")


def report(out, backends):
    lines = ["# Geometry detail in ordinary Paracraft worlds", "",
             "The seven close-up ellipsoids have different sizes and finishes but the same tessellation. "
             "The kinetic sculpture animates eleven nested groups and includes boxes, a cylinder, "
             "a cone and a custom profile. Both controls use the original geometry.", "",
             "| Backend | Scene | Full draws | Auto draws | Full triangles | Auto triangles | Mean RGB error |",
             "|---|---|---:|---:|---:|---:|---:|"]
    for b in backends:
        data = json.loads((out/f"{b}.json").read_text())
        for name, scene, full, auto, error in (("batch","Close-up","separate","batched","close_mae"),
                                                  ("mobile","Sculpture","original","mobile","mae")):
            a,c = data[full],data[auto]
            lines.append(f"| [{b}]({b}.json) | [{scene}]({b}-{name}.png) | "
                         f"[{a['draws']}]({b}-{name}-original.png) | {c['draws']} | "
                         f"{a['triangles']+a['shadowTriangles']:,} | {c['triangles']+c['shadowTriangles']:,} "
                         f"| {data[error]:.3f} |")
    lines.extend(["", "Counts include shadow draws. Mean error is per 8-bit channel over the whole 1280 × 720 frame.",
                  "", "## World compatibility", "",
                  "The camera approaches and retreats. Only the central sphere is eligible. "
                  "The other four shapes have an explicit opt-out, transparency, mirrored scale or low tessellation. "
                  "The test checks picking, reverses the camera just after a level switch, "
                  "adds and removes a block wall at each preset and restores the player.", ""])
    for b in backends:
        links = [("Near","near"),("Far","far")]
        for q in (1,5,9):
            links.extend([(f"Preset {q}",f"preset-{q}"),("Wall",f"wall-{q}")])
        links.append(("Restored","world"))
        lines.append(f"- **{b}** " + " · ".join(f"[{label}]({b}-{key}.png)" for label,key in links))
    (out/"report.md").write_text("\n".join(lines)+"\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts", type=Path, default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--port", type=int, default=18316)
    parser.add_argument("--web", default="http://127.0.0.1:18318")
    parser.add_argument("--backends", nargs="+", default=["metal","opengl","web"], choices=["metal","opengl","web"])
    args = parser.parse_args()
    args.mode = "paced"
    args.out = args.out.resolve()
    args.scripts = args.scripts.resolve()
    args.out.mkdir(parents=True)
    for backend in args.backends:
        if backend == "web":
            with sync_playwright() as pw, web_world(args,pw,VIEW) as (page,npl,gl,version,errors):
                check(npl, lambda path: page.screenshot(path=str(path)), args.out, backend)
        else:
            folder = args.out/backend
            folder.mkdir()
            client = ParacraftClient.launch_macos_qa(args.scripts,ROOT,folder,args.port,"en",backend)
            try:
                match_backing_size(client.run_npl, VIEW["width"], VIEW["height"])
                def save(path):
                    assert client.run_npl('return ParaMovie.TakeScreenShot("lod.png")')
                    (folder/"profile/lod.png").replace(path)
                check(client.run_npl, save, args.out, backend)
            finally:
                client.close()
    report(args.out, args.backends)


if __name__ == "__main__":
    main()
