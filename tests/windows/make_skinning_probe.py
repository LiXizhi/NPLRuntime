"""Generate a visual CPU/GPU skinning comparison with no input model.

    python tests/windows/make_skinning_probe.py build-win64/skin-probe

Use run_npl_code with skin.npl in a running 530 client, wait for the models
to load, take a CLI screenshot, then run skin-off.npl. Expect three aligned
boxes in each row (BMax above ParaX) on hardware, FL 9_3 and WARP. The old
CPU path only showed the left column. The probe uses a private mini scene.
"""

import argparse
import json
from pathlib import Path
from struct import pack


def name(text, token=1):
    return pack("<HI", token, len(text)) + text.encode("ascii")


def integers(*values):
    return pack("<HI" + "i" * len(values), 6, len(values), *values)


def floats(*values):
    return pack("<HI" + "f" * len(values), 7, len(values), *values)


def node(tag, data):
    return name(tag) + pack("<H", 10) + data + pack("<H", 11)


def model(kind):
    # Binary ParaX with one animated pass. The identity bone means all
    # three columns must keep the same shape despite different weights.
    raw = bytearray()
    indices = []
    faces = [(0, 1, 2, 3), (7, 6, 5, 4), (1, 5, 6, 2),
             (4, 0, 3, 7), (3, 2, 6, 7), (4, 5, 1, 0)]
    for x, weights, color in [(-.68, (255, 0, 0, 0), 0xff36da71),
                              (0, (0, 0, 0, 0), 0xffffad27),
                              (.68, (0, 0, 0, 255), 0xff2f93ff)]:
        base = len(raw) // 48
        for z in (-.11, .11):
            for dx, y in [(-.24, .2), (.24, .2), (.24, .92), (-.24, .92)]:
                raw += pack("<3f4B4x3f2f2I", x + dx, y, z, *weights, 0, 0, -1, .5, .5, color, color)
        for a, b, c, d in faces:
            indices.extend(base + j for j in (a, c, b, a, d, c))

    header = node("ParaXHeader", integers(*b"para", 1, 0, 0, 1, kind, 4)
                  + floats(-.95, 0, -.15, .95, 1, .15) + integers(0))
    body = node("XTextures", integers(1, 0, 0) + name("Texture/whitedot.png", 2) + pack("<H", 20))
    body += node("XVertices", integers(0, 48, len(raw) // 48, 0))
    count = len(indices)
    body += node("XIndices0", integers(count, len(raw)))
    raw += pack("<" + "H" * count, *indices)
    body += node("XGeosets", integers(1, 0, 0, 0, 0, 0, count, 0, 0, 0, 0) + floats(0, 0, 0))
    body += node("XRenderPass", integers(1, 0, count, 0, 0, 0) + floats(0) + integers(-1, -1, -1, 0, 0, 0, 0))
    bone = [1, 0, 0, -1, -1]
    for value in [(0, 0, 0), (0, 0, 0, 1), (1, 1, 1)]:
        offset = len(raw)
        bone.extend((1, -1, 1, offset, 2, offset + 8, 2, offset + 16))
        raw += pack("<4I" + "f" * (2 * len(value)), 0, 1, 0, 1000, *value, *value)
    body += node("XBones", integers(*bone) + floats(0, 0, 0))
    body += node("XAnimations", integers(1, 0, 0, 1000) + floats(0) + integers(1, 0, 0, 0, 0)
                 + floats(0, 0, 0, 0, 0, 0, 0) + integers(0, 0))
    words = len(raw) // 4
    data = name("XDWORDArray") + name("ParaXRawData") + pack("<HHII", 10, 6, 1 + words, words)
    return b"xof 0303bin 0032" + header + node("ParaXBody", body) + data + raw + pack("<H", 11)


RESET = """local key = "SkinWeightProbe"
ParaUI.Destroy(key)
local view = ParaScene.GetMiniSceneGraph(key)
view:EnableActiveRendering(false)
view:Reset()
"""

SHOW = """view:SetRenderTargetSize(512,512)
view:EnableCamera(true)
view:EnableActiveRendering(true)
view:SetBackGroundColor("27 37 54 255")
local att = view:GetAttributeObject()
for _,field in ipairs({"ShowSky","EnableFog","EnableLight","EnableSunLight"}) do
    att:SetField(field,false)
end
for i,name in ipairs({"skin-bmax.x","skin-parax.x"}) do
    local asset = ParaAsset.LoadParaX("",root..name)
    asset:LoadAsset()
    local obj = ParaScene.CreateCharacter(key..i,asset,"",true,0.1,0,1)
    assert(obj and obj:IsValid(),name)
    obj:SetPosition(0,(2-i)*0.95,0)
    view:AddChild(obj)
end
view:GetAttributeObjectCamera():SetField("NearPlane",.05)
view:GetAttributeObjectCamera():SetField("FieldOfView",.85)
view:CameraSetLookAtPos(0,1.04,0)
view:CameraSetEyePos(0,1.04,-2.65)
local box = ParaUI.CreateUIObject("container",key,"_ct",-230,-230,460,460)
box.enabled=false
box.zorder=3000
box:AttachToRoot()
box:SetBGImage(view:GetTexture())
local a=ParaEngine.GetAttributeObject()
return {low=a:GetField("IsLowEndDevice",false),ps=a:GetField("PixelShaderVersion",0)}
"""


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    dest = parser.parse_args().output.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    (dest / "skin-bmax.x").write_bytes(model(4))
    (dest / "skin-parax.x").write_bytes(model(0))
    root = json.dumps(dest.as_posix() + "/", ensure_ascii=False)
    (dest / "skin.npl").write_text("local root = " + root + "\n" + RESET + SHOW, encoding="utf-8")
    (dest / "skin-off.npl").write_text(RESET + "return true\n", encoding="utf-8")
