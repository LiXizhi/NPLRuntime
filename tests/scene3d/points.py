"""Mixed opaque receiver checks and GPU-synchronized moving point lights on Film 9."""

import argparse
import json
import os
import sys
import time
from pathlib import Path
from unittest.mock import patch

from PIL import Image, ImageChops, ImageStat
from playwright.sync_api import sync_playwright

from benchmark import ROOT, ParacraftClient, VIEW, SYNC_GL, match_backing_size, web_world, summary

sys.path.insert(0, str(ROOT / "tests/windows"))
from make_skinning_probe import model

# The existing binary ParaX and BMax fixtures use the same identity animation.
# Keep both inside the disposable world. Use explicit byte counts for embedded zeros.
CREATE = """
NPL.load("(gl)script/ide/System/Scene/Scene3D/Scene3D.lua")
local qa=commonlib.gettable("PointQA")
local player=GameLogic.GetPlayer()
player:SetVisible(false)
GameLogic.GetShaderManager():ApplyQualityPreset(9)
GameLogic.GetSim():SetTimeOfDayStd(.28)
ParaCamera.GetAttributeObject():SetField("EnableBlockCollision",false)
ParaCamera.GetAttributeObject():SetField("FieldOfView",.83)
ParaCamera.SetEyePos(7,.11,math.pi/2)
ParaEngine.GetAttributeObject():SetField("ProfileUnlimitedFPS",true)
GameLogic.RunCommand("/hide quickselectbar")
local x,y,z=player:GetPosition()
local bx,by,bz=player:GetBlockPos()
local b=commonlib.gettable("MyCompany.Aries.Game.BlockEngine")
for dx=-10,10 do
    for dy=0,9 do b:SetBlock(bx+dx,by+dy,bz-3,1,0,0) end
end
for i,hex in ipairs({"PARAX_DATA","BMAX_DATA"}) do
    local path=ParaWorld.GetWorldDirectory().."receiver"..i..".x"
    local f=ParaIO.open(path,"w")
    assert(f:IsValid())
    local bytes=hex:gsub("..",function(h) return string.char(tonumber(h,16)) end)
    assert(f:WriteString(bytes,#bytes)==#bytes)
    f:close()
    local asset=ParaAsset.LoadParaX("",path)
    asset:LoadAsset()
    local obj=ParaScene.CreateCharacter("receiver"..i,asset,"",true,.1,0,1)
    assert(obj and obj:IsValid())
    obj:SetPosition(x+(i==1 and 2.7 or -2.7),y+.94,z)
    obj:SetFacing(math.pi)
    ParaScene.Attach(obj)
    qa[i]=obj
end
qa.s=System.Scene.Scene3D.create({origin={x,y,z}})
local s=qa.s
local _,_,wz=b:real_top(bx,by,bz-3)
qa.front=(wz-z)/s.unit+.5
s:sphere(.62,s:physical{color="#aaaacc",roughness=.35,clearcoat=.5}):position(.75,1.5,0)
s:sphere(.62,s:material{color="#aaac9c"}):position(-.75,1.5,0)
s:flush()
-- A separate emitter scene with a different scale and origin, and no meshes.
qa.e=System.Scene.Scene3D.create({origin={x,y+1.5,z},unit=.5})
function qa.createLight(name,range,color)
    local l=ParaScene.CreateObject("CLightObject",name,x,y+1.55,z+1.1)
    l:SetAttribute(0x8000,true)
    l:SetField("RenderDistance",100)
    l:SetField("IsDeferredLightOnly",true)
    l:SetField("Range",range)
    l:SetField("LightType",1)
    l:SetField("Diffuse",color)
    l:SetField("Attenuation0",.22)
    l:SetField("Attenuation1",0)
    l:SetField("Attenuation2",.035)
    ParaScene.Attach(l)
    return l
end
return {x,y,z,qa.front,s.unit,b:GetBlockId(bx,by+2,bz-3)}
""".replace(
    "PARAX_DATA", model(0).hex()
).replace(
    "BMAX_DATA", model(4).hex()
)

# Repeatable motion, in scene units. All positions change on every update,
# independent of the renderer's submission rate. Both layouts use the same
# radius and number of lights. Lower intensity in the cluster avoids clipping.
MOTION = """
local q=PointQA
-- GameLogic.frameMoved runs at the simulation rate. For this stress test,
-- submit fresh positions at the end of every opaque composite instead.
local fancy=GameLogic.GetShaderManager():GetFancyShader()
local composite=fancy.OnCompositeQuadRendering
function fancy:OnCompositeQuadRendering(ps,pass)
    composite(self,ps,pass)
    if pass==0 and q.update then q.update() end
end
local pool={}
function q.move(count,layout)
    local cluster=layout=="cluster"
    local native=layout=="native"
    for j=1,#pool do pool[j]:SetVisible(native and j<=count) end
    local s=q.s
    local values,x,y,phase={},{},{},{}
    local nx=math.max(1,math.ceil(math.sqrt(count*2)))
    local ny=math.max(1,math.ceil(count/nx))
    local gain=cluster and 8/math.max(1,count) or 1.7
    for j=0,count-1 do
        local i=j*7
        x[j]=((j%nx+.5)/nx-.5)*(cluster and .82 or 10.0)
        y[j]=(cluster and 2.6 or 2.26)+((math.floor(j/nx)+.5)/ny-.5)*(cluster and .65 or 4.15)
        phase[j]=j*2.39996
        values[i+4]=gain*(j%3==0 and 1 or .08)
        values[i+5]=gain*(j%3==1 and 1 or .08)
        values[i+6]=gain*(j%3==2 and 1 or .08)
        values[i+7]=.53
        if native and not pool[j+1] then
            pool[j+1]=q.createLight("Moving"..j,.53*s.unit,{values[i+4],values[i+5],values[i+6]})
        end
    end
    s:clearPointLights()
    q.ticks=0
    local function update()
        q.ticks=q.ticks+1
        local angle=q.ticks*.055
        for j=0,count-1 do
            local i=j*7
            local a=phase[j]+angle
            values[i+1]=x[j]+math.sin(a)*.10
            values[i+2]=y[j]+math.cos(a)*.09
            values[i+3]=q.front+.21+math.sin(2*a)*.04
            if native then
                pool[j+1]:SetPosition(s.x+s.unit*values[i+1], s.y+s.unit*values[i+2], s.z+s.unit*values[i+3])
            end
        end
        if not native then s:pointLights(values) end
    end
    q.update=update
    update()
end
return true
"""

STATE = """
local b=ParaTerrain.GetBlockAttributeObject()
local m=GameLogic.GetShaderManager()
return {grid=b:GetField("DeferredPointGrid",{0,0,0,0}),stats=b:GetField("DeferredPointStats",{0,0,0,0}),
    frames=PointQA.ticks or 0,film=m:GetFancyShader().FilmEnabled,preset=m:GetQualityPreset(),
    backing=ParaEngine.GetAttributeObject():GetField("WindowResolution",{0,0})}
"""


def run(args, backend, npl, save, page=None):
    print(backend, npl(CREATE), flush=True)
    time.sleep(2)

    def picture(name, code):
        npl("local q=PointQA " + code + " return true")
        time.sleep(0.6)
        state = npl(STATE)
        print(name, state, flush=True)
        save(args.out / f"{backend}-{name}.png")
        return state

    dark = picture("off", "")
    source = picture("scene", 'q.e:pointLight(0,.1,2.2,"#ff4822",14,6)')
    native = picture(
        "native", 'q.e:clearPointLights() q.light=q.createLight("PointQA.Native",7,{.25,.8,1})'
    )
    both = picture("both", 'q.e:pointLight(0,.1,2.2,"#ff4822",14,6)')
    reset = picture("reset", "q.e:dispose() q.light:SetVisible(false)")
    assert [s["grid"][2] for s in (dark, source, native, both, reset)] == [0, 1, 1, 2, 0]
    # Lights 2..5 are beyond the wall. Light 1 must be identical in the
    # direct short list and the tiled path, including its vertical position.
    picture("single", 'q.s:pointLight(1.4,3.32,q.front+.39,"#227aff",1.24,10)')
    tiled = picture("tiled", """for i=2,5 do q.s:pointLight(0,2,-4,"#001122",.1,1,i) end""")
    assert tiled["grid"][0:3] == [40, 23, 5]
    # Match the total energy of the single lamp. Capping the tile list or
    # dropping indices would make the illuminated patch measurably darker.
    energy = picture(
        "energy",
        """
        local lights={}
        for i=0,999 do
            local j=i*7
            lights[j+1],lights[j+2],lights[j+3]=1.4,3.32,q.front+.39
            lights[j+4],lights[j+5],lights[j+6],lights[j+7]=34/25500,122/25500,.01,1.24
        end
        q.s:pointLights(lights)
    """,
    )
    assert energy["grid"][2] == energy["stats"][2] == 1000, energy
    hidden = picture(
        "hidden",
        """
        q.s:clearPointLights():pointLight(0,0,40,"#ffffff",2,1,1000)
    """,
    )
    assert hidden["grid"][2] == 0 and hidden["stats"][0] == 1, hidden

    # The same finish must read identically from the first and last page,
    # including a second scene's environment and the edge of the 10-bit ID.
    picture(
        "first",
        """
        q.s:clearPointLights()
        function q.palette(count)
            if q.p then q.p:dispose() end
            local p=System.Scene.Scene3D.create({origin={q.s.x,q.s.y,q.s.z}})
            q.p=p
            p:environment("#dd77dd","#eeeeaa",.72)
            local mesh=p:boxGeometry(.85,.85,.85)
            for i=1,count do
                p:mesh(mesh,p:physical{roughness=i/1100}):position(i,1,30)
            end
            p:mesh(mesh,p:physical{color="#aaeeaa",metalness=.5,emissive="#0022ee"}):position(0,3.25,0)
            p:flush()
        end
        q.palette(0)
    """,
    )
    last = picture("last", "q.palette(1022)")
    assert last["stats"][3] == 0, last
    overflow = picture("overflow", "q.palette(1023)")
    assert overflow["stats"][3] == 1, overflow
    npl("PointQA.p:dispose() return true")

    def diff(a, b, box=None):
        def load(name):
            with Image.open(args.out / f"{backend}-{name}.png") as image:
                return image.convert("RGB").crop(box)

        change = ImageChops.difference(load(a), load(b))
        return round(sum(ImageStat.Stat(change).mean) / 3, 3)

    regions = {
        "parax": (217, 342, 276, 413),
        "physical": (495, 340, 578, 401),
        "standard": (690, 340, 759, 401),
        "bmax": (852, 343, 901, 411),
        "blocks": (400, 140, 880, 270),
    }
    changes = {
        source: {key: diff("off", source, box) for key, box in regions.items()}
        for source in ("scene", "native", "both")
    }
    changes.update(
        reset=diff("off", "reset"),
        tile=diff("single", "tiled"),
        spot=diff("off", "single", (390, 64, 635, 260)),
    )
    changes.update(energy=diff("single", "energy", (390, 64, 635, 260)), hidden=diff("off", "hidden"))
    swatch = (595, 120, 690, 206)
    changes.update(palette=diff("first", "last", swatch), swatch=diff("off", "first", swatch))
    assert changes["palette"] < 0.5 and changes["swatch"] > 3, changes
    print("receiver changes", changes, flush=True)
    (args.out / f"{backend}-receivers.json").write_text(json.dumps(changes, indent=2))
    assert all(v > 2 for k in ("scene", "native") for v in changes[k].values())
    assert changes["reset"] < 1 and changes["tile"] < 0.4 and changes["spot"] > 1, changes
    assert changes["energy"] < 0.5 and changes["hidden"] < 1, changes
    if not args.frames:
        return
    npl(MOTION)
    samples = args.frames + 30
    for trial in range(args.runs):
        cases = [("spread", count) for count in (0, 4, 32, 128, 512, 1000)]
        cases.extend(("cluster", count) for count in (128, 512, 1000))
        if trial % 2:
            cases.reverse()
        cases.extend(("native", count) for count in (128, 1000))
        for layout, count in cases:
            if page:
                page.evaluate("window.readbackTimes.length=0")
            npl(
                f'PointQA.move({count},"{layout}") ParaScene3D("capture",PointQA.s.handle,{samples}) return true'
            )
            deadline = time.monotonic() + 100
            while time.monotonic() < deadline:
                time.sleep(0.3)
                if npl('return #ParaScene3D("frames",PointQA.s.handle)') == samples:
                    break
            frames = npl('return ParaScene3D("frames",PointQA.s.handle)')[30:]
            state = npl(STATE)
            if page:
                assert page.evaluate("window.readbackTimes.length") >= samples
            assert len(frames) == args.frames
            assert state["film"] and state["preset"] == 9 and state["backing"] == [1280, 720]
            assert state["grid"][2] == state["stats"][0] == count and state["stats"][3] == 0, state
            assert state["frames"] >= samples, state
            row = dict(
                backend=backend, run=trial + 1, count=count, layout=layout, state=state, **summary(frames)
            )
            print(row, flush=True)
            with (args.out / "points.jsonl").open("a") as stream:
                stream.write(json.dumps(dict(row, frames=frames)) + "\n")
            if trial == 0 and count == 1000:
                save(args.out / f"{backend}-{layout}-1000.png")
    npl("GameLogic.GetShaderManager():GetFancyShader().OnCompositeQuadRendering=nil return true")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts", type=Path, default=ROOT.parent / "ParaEngine/paraworld")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--frames", type=int, default=120)
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--port", type=int, default=18317)
    parser.add_argument("--web", default="http://127.0.0.1:18318")
    parser.add_argument("--backends", nargs="+", default=["metal", "web"], choices=["metal", "web"])
    args = parser.parse_args()
    args.mode = "sync"
    args.scripts = args.scripts.resolve()
    args.out = args.out.resolve()
    args.out.mkdir(parents=True)
    for backend in args.backends:
        if backend == "web":
            with sync_playwright() as pw, web_world(args, pw, VIEW) as (page, npl, gl, version, errors):
                print(version, gl, flush=True)
                assert "SwiftShader" not in gl[2]
                page.evaluate(SYNC_GL)
                run(args, backend, npl, lambda p: page.screenshot(path=str(p)), page)
        else:
            folder = args.out / backend
            folder.mkdir()
            with patch.dict(os.environ, PE_METAL_OFFSCREEN_SYNC="1"):
                client = ParacraftClient.launch_macos_qa(
                    args.scripts, ROOT, folder, args.port, "en", backend
                )
            try:
                match_backing_size(client.run_npl, 1280, 720)

                def save(path):
                    assert client.run_npl('return ParaMovie.TakeScreenShot("point.png")')
                    (folder / "profile/point.png").replace(path)

                run(args, backend, lambda code: client.run_npl(code, timeout=90), save)
            finally:
                client.close()
            assert "Metal offscreen sync 1280x720" in (folder / "profile/log.txt").read_text(
                errors="replace"
            )


if __name__ == "__main__":
    main()
