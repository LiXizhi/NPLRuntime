"""Interaction, rig and world-cost probes. Run only in a fresh, isolated QA profile."""
import argparse
import time
from pathlib import Path

from colorcheck import compare_color_paths
from benchmark import ParacraftClient, ROOT, match_backing_size, summary

SCENE = "Scene3DCourtyard.scene"
START = """
NPL.load("(gl)script/test/TestScene3D.lua")
NPL.load("(gl)script/test/Scene3DCourtyard.lua")
NPL.load("(gl)script/test/Scene3DRig.lua")
local checks=TestScene3D.run()
Scene3DCourtyard.scene=Scene3DCourtyard.start(12)
return checks
"""
WALL = """
local blocks=commonlib.gettable("MyCompany.Aries.Game.BlockEngine")
local x,y,z=GameLogic.GetPlayer():GetBlockPos()
ParaCamera.GetAttributeObject():SetField("EnableBlockCollision",false)
for i=-1,1 do
    for j=0,3 do blocks:SetBlock(x+i,y+j,z+4,%d,0,0) end
end
return blocks:GetBlockId(x,y+2,z+4)
"""
HELP_EXAMPLE = r"""
NPL.load("(gl)script/apps/Aries/Creator/Game/Code/CodeBlocklyDef/CodeBlocklyDef_Looks.lua")
local api=MyCompany.Aries.Game.Code
local example
for _,item in ipairs(api.CodeBlocklyDef.CodeBlocklyDef_Looks.GetCmds()) do
    if item.funcName=="createScene3D" then example=item.examples[1].code end
end
assert(example)
local block=api.CodeBlock:new():Init({
    GetBlockPos=function()
        local x,y,z=GameLogic.GetPlayer():GetBlockPos()
        return x,y-1,z
    end,
    GetDisplayName=function() return "Scene3D Help QA" end,
    GetLanguageConfigFile=function() end,
    IsAllowFastMode=function() return false end,
    IsStepMode=function() return false end,
    SetLastCommandResult=function() end,
})
Scene3DCourtyard.block=block
block:RunAsCodeBlock(example.."\nqaBird=bird")
return block:GetCodeEnv().qaBird~=nil
"""


def capture(npl, count=90):
    npl(f'ParaScene3D("capture",{SCENE}.handle,{count+30}) return true')
    until=time.monotonic()+35
    while time.monotonic()<until:
        time.sleep(.5)
        if npl(f'return #ParaScene3D("frames",{SCENE}.handle)') == count+30:
            return summary(npl(f'return ParaScene3D("frames",{SCENE}.handle)')[30:])
    raise TimeoutError("Scene3D frame capture did not complete")



def verify(client, out, movies):
    npl=client.run_npl
    def shot(name):
        time.sleep(.3)
        client.save_screenshot_webp(out/(name+".webp"),1280,720,94)

    def click(x,y):
        client.human_input([dict(type="click",x=x,y=y)])
        time.sleep(.18)

    def check(label, result):
        print(label, result, flush=True)
        if not result:
            raise AssertionError(label)

    check("Regression checks", npl(START)>=33)
    time.sleep(1.6)
    shot("courtyard")
    compare_color_paths(npl, lambda p: client.save_screenshot_webp(p,1280,720,100), out, ".webp")
    check("Nearest visible bird", npl("""
        local h=System.Scene.Scene3D.pick(640,405,90)
        Scene3DCourtyard.target=h and h.group
        return h and h.group.state=="idle" and h.part~=h.group
    """))
    click(640,405)
    check("Take off",npl('return Scene3DCourtyard.target.state=="fly"'))
    shot("takeoff")
    x,y=npl("""
        for y=180,490,8 do
            local hit=System.Scene.Scene3D.pick(640,y,90)
            if hit and hit.group==Scene3DCourtyard.target then return {640,y} end
        end
    """)
    click(x,y+12)
    check("Land",npl('return Scene3DCourtyard.target.state=="idle"'))
    check("Wall added",npl(WALL%1)==1)
    shot("wall")
    click(640,405)
    check("Wall intercepts click", npl('return Scene3DCourtyard.target.state=="idle"'))
    npl(WALL%0)
    if movies:
        def step(i):
            if i in [12,64]:
                npl('Scene3DCourtyard.target:send("tap") return true')
            npl(f"{SCENE}:step(1/24) return true")
        npl(f"{SCENE}:pause(true) return true")
        client.record_sequence_mp4(out/"courtyard.mp4",96,24,.018,step,1024,576)
    npl(f"{SCENE}:dispose() return true")
    check("Looks example compiled",npl(HELP_EXAMPLE))
    shot("code-block")
    x,y=npl("""
        for y=160,650,4 do
            local hit=System.Scene.Scene3D.pick(640,y,90)
            if hit then return {640,y+12} end
        end
    """)
    click(x,y)
    check("Code Block click starts hop",npl("""
        local bird=Scene3DCourtyard.block:GetCodeEnv().qaBird
        return bird.playing~=nil
    """))
    check("Stop releases scene",npl("""
        local block=Scene3DCourtyard.block
        local s=block:GetCodeEnv().qaBird.scene
        block:Stop()
        return s.dead
    """))
    npl("""
        local s=Scene3DCourtyard.start(0)
        Scene3DCourtyard.scene=s
        ParaCamera.SetEyePos(5,.16,math.pi/2)
        Scene3DRig.bird=Scene3DRig.create(s,-.7)
        return true
    """)
    shot("walker")
    check("Weighted mesh responds to joint motion", npl("""
        local b=Scene3DRig.bird
        b:send("tap")
        b:step(.15)
        return b.state=="fly" and b:stats().skins>=2
    """))
    shot("flight")
    if movies:
        client.record_sequence_mp4(out/"rig.mp4",48,10,.055,
            lambda i:npl('Scene3DRig.bird:send("tap") return true') if i in (10,32) else None,
            1024,576)
    if movies:
        npl(f"""
            {SCENE}:dispose()
            {SCENE}=Scene3DCourtyard.start(1000)
            {SCENE}:pause(true)
            return true
        """)
        def approach(i):
            # An approach and retreat at the same angle as the cost comparison.
            distance = 2.6 + 5.4*abs(i-48)/48
            npl(f"ParaCamera.SetEyePos({distance},.56,math.pi/2) {SCENE}:step(1/24) return true")
        client.record_sequence_mp4(out/"approach.mp4",97,24,.025,approach,1024,576)
    # The feature isolation series is diagnostic. Only preset 5 with the complete
    # game is used by benchmark.py. Keep the same camera and player state here.
    npl(f"""
        {SCENE}:dispose()
        ParaCamera.SetEyePos(8,.225,math.pi/2)
        ParaEngine.GetAttributeObject():SetField("ProfileUnlimitedFPS",true)
        {SCENE}=System.Scene.Scene3D.create({{origin={{GameLogic.GetPlayer():GetPosition()}}}})
        return true
    """)
    match_backing_size(npl)
    for preset in (1,2,5):
        npl(f'GameLogic.GetShaderManager():ApplyQualityPreset({preset}) return true')
        print("World only",preset,capture(npl),flush=True)
    npl(f"Scene3DCourtyard.build({SCENE},0) return true")
    print("Courtyard without birds",capture(npl),flush=True)
    # Keep synthetic scene-only updates and script heap counts outside frame runs.
    for count in [12, 100, 1000]:
        result=npl(f"""
            {SCENE}:dispose()
            collectgarbage("collect")
            local start=collectgarbage("count")
            local s=Scene3DCourtyard.start({count}):pause(true)
            {SCENE}=s
            s:step(0)
            collectgarbage("collect")
            local memory=collectgarbage("count")-start
            local t=ParaGlobal.timeGetTime()
            for i=1,120 do s:step(1/60) end
            return {{nplKiB=memory,msPerStep=(ParaGlobal.timeGetTime()-t)/120,nodes=s.nextId}}
        """)
        print("CPU pose and bounds",count,result,flush=True)
    print("Weighted wings",npl(f"""
        {SCENE}:dispose()
        local s=Scene3DCourtyard.start(0):pause(true)
        {SCENE}=s
        local bird=Scene3DRig.create(s,0)
        for i=1,12 do
            local b=(i==1 and bird or bird:clone())
            b:position((i%4-1.5)*2.2,1.1,math.floor((i-1)/4)*2-2)
            b:play("fly",{{phase=i*.173%1}})
        end
        s:step(0)
        local t=ParaGlobal.timeGetTime()
        for i=1,120 do s:step(1/60) end
        return {{msPerStep=(ParaGlobal.timeGetTime()-t)/120,skins=s:stats().skins}}
    """),flush=True)
    shot("weighted-flock")
    print("Weighted draw counts",npl(f"return {SCENE}:stats()"),flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts",type=Path,default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--renderer",default="metal",choices=["metal","opengl"])
    parser.add_argument("--movies",action="store_true")
    args=parser.parse_args()
    out=args.out.resolve()
    out.mkdir(parents=True)
    client=ParacraftClient.launch_macos_qa(args.scripts.resolve(),ROOT,out,18315,"en",args.renderer)
    try:
        verify(client,out,args.movies)
    finally:
        client.close()


if __name__=="__main__":
    main()
