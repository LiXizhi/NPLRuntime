"""Run the actual NPL builders offline, recording their geometry and animation submissions."""
import argparse
import json
from pathlib import Path
from lupa.lua51 import LuaRuntime

ROOT = Path(__file__).resolve().parents[2]

# Only the native calls are stubbed. The mesh builders, palettes, layout,
# parenting, clips, light selection and phases are the ones used in game.
BOOT = """
NPL={load=function() end}
commonlib={}
function commonlib.gettable(name)
    local t=_G
    for k in name:gmatch("[^%.]+") do
        t[k]=t[k] or {}
        t=t[k]
    end
    return t
end
function commonlib.inherit(_,class)
    class.__index=class
    function class:new(obj) return setmetatable(obj,self) end
    return class
end
local game=commonlib.gettable("MyCompany.Aries.Game.GameLogic")
game.Connect=function() end
function ParaScene3D(op,handle,...)
    if op=="create" then return 1 end
    if op=="geometry" or op=="environment" or op=="lamp" or op=="animate" then
        capture(op,...)
    else
        assert(op=="sync",op)
    end
end
"""


def export(scripts, count):
    lua = LuaRuntime()
    result = dict(geometry=[], lamps=[], clips=[], nodes=[])
    def capture(op, *args):
        if op == "geometry":
            i, vertices, indices, closed = args[:4]  # Export the authored mesh, independent of engine LOD.
            assert i == len(result["geometry"])+1
            result["geometry"].append([list(vertices.values()), [k-1 for k in indices.values()], closed])
        elif op == "environment":
            result["environment"] = args
        elif op == "lamp":
            result["lamps"].append(args)
        elif op == "animate":
            node, tracks, duration, speed, phase, fade, loop = args
            assert loop
            result["clips"].append([node, duration, speed, phase, fade,
                                    [list(track.values()) for track in tracks.values()]])
    lua.globals().capture = capture
    lua.execute(BOOT)
    for script in ("Geometry", "Scene3D", "Animation"):
        lua.execute((scripts/f"script/ide/System/Scene/Scene3D/{script}.lua").read_text())
    lua.execute((scripts/"script/test/Scene3DLanterns.lua").read_text())
    scene = lua.eval("""function(count)
        return Scene3DLanterns.build(System.Scene.Scene3D.create({origin={0,0,0},unit=1}),count)
    end""")(count)
    for i in range(1, scene.nextId+1):
        row = list(scene.nodes[i].data.values())
        assert row[0] == i and row[1] < i and not any(row[12:15])
        result["nodes"].append(row)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts",type=Path,default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--birds",type=int,nargs="+",default=[12,100,1000])
    args = parser.parse_args()
    out = ROOT/"build/scene3d/film"
    out.mkdir(exist_ok=True,parents=True)
    for count in [0]+args.birds:
        data = export(args.scripts,count)
        meshes = sum(bool(n[2]) for n in data["nodes"])
        if not count:
            background = meshes
        data["parts"] = meshes-background
        print(count,len(data["nodes"]),meshes,data["parts"],len(data["clips"]))
        (out/f"{count}.json").write_text(json.dumps(data,separators=(",",":"),allow_nan=False))


if __name__ == "__main__":
    main()
