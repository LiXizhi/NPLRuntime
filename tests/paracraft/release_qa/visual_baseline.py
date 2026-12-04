"""Capture native visual workflows in a hidden macOS client and a disposable world."""

import argparse
import json
import shutil
import subprocess
import tempfile
import time
from io import BytesIO
from pathlib import Path

from PIL import Image
from paracraft_driver import ParacraftClient, find_free_port

ROOT = Path(__file__).resolve().parents[3]
QA = ROOT / "build/paracraft-qa"
STATE = 'local V=commonlib.gettable("MyCompany.Aries.Game.ReleaseQA.VisualState"); '
INIT = """
local login=NPL.load("(gl)Mod/WorldShare/cellar/MainLogin/MainLogin.lua"); login:Close()
System.options.disable_click_to_continue=true
MyCompany.Aries.Desktop.GUIHelper.ClickToContinue.Show(false)
function V.qaModule(file,name)
 NPL.load("(gl)script/apps/Aries/Creator/Game/"..file..".lua")
 return commonlib.gettable("MyCompany.Aries."..name)
end
V.QB=MyCompany.Aries.Game.BlockEngine
V.QE=MyCompany.Aries.Game.EntityManager
V.QP=V.QE.GetPlayer()
V.QX,V.QY,V.QZ=V.QP:GetBlockPos()
while V.QY>0 and V.QB:GetBlockId(V.QX,V.QY-1,V.QZ)==0 do V.QY=V.QY-1 end
V.QC=ParaCamera.GetAttributeObject()
V.QC:SetField("CameraObjectDistance",10)
V.QC:SetField("CameraLiftupAngle",0.36)
V.QU=V.qaModule("mcml2/UIWindowManager","Game.mcml2.UIWindowManager")
return true
"""


def cases():
    yield (
        "build",
        "Block construction",
        [
            (
                "Foundation",
                "for x=-4,4 do for z=-3,3 do V.QB:SetBlock(V.QX+x,V.QY-1,V.QZ+z,62) end end; return V.QB:GetBlockId(V.QX+4,V.QY-1,V.QZ)==62",
            ),
            (
                "Four corner pillars",
                "for x=-4,4,8 do for z=-3,3,6 do for y=0,3 do V.QB:SetBlock(V.QX+x,V.QY+y,V.QZ+z,10,4) end end end; return V.QB:GetBlockId(V.QX+4,V.QY+3,V.QZ+3)==10",
            ),
            (
                "Roof beams",
                "for x=-4,4 do for z=-3,3,6 do V.QB:SetBlock(V.QX+x,V.QY+4,V.QZ+z,62) end end; return V.QB:GetBlockId(V.QX,V.QY+4,V.QZ+3)==62",
            ),
        ],
        "",
    )
    yield (
        "camera",
        "Camera orbit and framing",
        [
            (
                label,
                f'V.QC:SetField("CameraRotY",{yaw}); V.QC:SetField("CameraLiftupAngle",{pitch}); V.QC:SetField("CameraObjectDistance",{dist}); return math.abs(V.QC:GetField("CameraObjectDistance",0)-{dist})<0.1',
            )
            for label, yaw, pitch, dist in [
                ("Front elevation", 0, 0.12, 11),
                ("Diagonal view", 0.8, 0.47, 13),
                ("Overhead view", 1.6, 1.15, 14),
            ]
        ],
        'V.QC:SetField("CameraLiftupAngle",0.37); V.QC:SetField("CameraObjectDistance",11)',
    )
    yield (
        "lighting",
        "World lighting and rain",
        [
            (
                label,
                f'GameLogic.RunCommand("/time {hour}"); GameLogic.RunCommand("/rain {rain}"); return math.abs(ParaScene.GetTimeOfDaySTD()-{hour})<0.03 and GameLogic.GetSkyEntity():GetRainStrength()=={rain}',
            )
            for label, hour, rain in [
                ("Midday", 0.5, 0),
                ("Dusk and rain", 0.75, 6),
                ("Night", 0.95, 0),
            ]
        ],
        'GameLogic.RunCommand("/time 0.5"); GameLogic.RunCommand("/rain 0")',
    )
    yield (
        "inventory",
        "Build inventory categories",
        [
            (
                label,
                (
                    'GameLogic.ShowBuilder(true); V.QBag=V.qaModule("Areas/BuilderFramePage","Creator.Game.Desktop.BuilderFramePage"); '
                    if i == 1
                    else ""
                )
                + f"V.QBag.OnChangeCategory({i}); return V.QBag.category_index=={i} and #V.QBag.Current_Item_DS>0",
            )
            for i, label in [
                (1, "Building materials"),
                (2, "Movie items"),
                (3, "Code items"),
            ]
        ],
        "GameLogic.ShowBuilder(false)",
    )
    yield (
        "settings",
        "Settings navigation",
        [
            (
                label,
                (
                    'V.QS=V.qaModule("Areas/SystemSettingsPage","Creator.Game.Desktop.SystemSettingsPage"); V.QS.ShowPage(); '
                    if i == 1
                    else ""
                )
                + f"V.QS.v2_page:GetPageScope().OnSelectNav({i}); return V.QS.category_ds_index=={i}",
            )
            for i, label in [(1, "Display"), (2, "Audio"), (3, "Controls")]
        ],
        'V.QU.Close("SystemSettingsPage.ShowPage.V2")',
    )
    yield (
        "skins",
        "Settings theme changes",
        [
            (
                skin.capitalize(),
                (
                    'V.QS=V.qaModule("Areas/SystemSettingsPage","Creator.Game.Desktop.SystemSettingsPage"); V.QS.ShowPage(); V.Skins=V.qaModule("mcml2/UISkinManager","Game.mcml2.UISkinManager"); '
                    if skin == "light"
                    else ""
                )
                + f'V.Skins.SetSkin("{skin}",false); return V.Skins.GetCurrentSkin()=="{skin}" and V.QU.IsVisible("SystemSettingsPage.ShowPage.V2")',
            )
            for skin in ("light", "cyber", "graphite")
        ],
        'V.Skins.SetSkin("dark",false); V.QU.Close("SystemSettingsPage.ShowPage.V2")',
    )
    yield (
        "vehicles",
        "Vehicle workshop and recipe previews",
        [
            (
                label,
                (
                    'V.QV=V.qaModule("Tasks/Vehicle/VehicleLibraryPage","Game.Tasks.Vehicle.VehicleLibraryPage"); V.QV.ShowPage(); '
                    if recipe == "sports_car"
                    else ""
                )
                + f'V.QV.OnSelectCategory("{cat}"); V.QV.OnClickCard("{recipe}"); return V.QV.selectedRecipeId=="{recipe}" and V.QV.GetSelectedPreviewPath()~=""',
            )
            for cat, recipe, label in [
                ("car", "sports_car", "Sports car"),
                ("ship", "speedboat", "Speedboat"),
                ("plane", "biplane", "Biplane"),
            ]
        ],
        "V.QV.OnClose()",
    )
    yield (
        "contraptions",
        "Physics contraption library",
        [
            (
                label,
                (
                    'V.QK=V.qaModule("Tasks/PhysicsContraption/PhysicsContraptionLibraryPage","Game.Tasks.PhysicsContraption.PhysicsContraptionLibraryPage"); V.QK.ShowPage(); '
                    if recipe == "bounce_pad"
                    else ""
                )
                + f'V.QK.OnSelectCategory("{cat}"); V.QK.OnClickCard("{recipe}"); return V.QK.selectedRecipeId=="{recipe}"',
            )
            for cat, recipe, label in [
                ("surface", "bounce_pad", "Bounce pad"),
                ("compound", "chain_bridge", "Chain bridge"),
                ("rule", "teleporter", "Teleporter"),
            ]
        ],
        "V.QK.OnClose()",
    )
    yield (
        "nature",
        "Nature journal specimens",
        [
            (
                label,
                (
                    'V.QJ=V.qaModule("Tasks/Nature/NatureJournal","Game.Tasks.Nature.NatureJournal"); V.QJ.ShowPage(); '
                    if i == 1
                    else ""
                )
                + f'local p=V.QU.GetPage("NatureJournal.ShowPage"); local row=V.QJ.GetDataSource()[{i}]; V.QJ.RecordSighting(row.name); p:GetPageScope().Choose({i}); return p.journalSpecies==row.name',
            )
            for i, label in [(1, "Wild Berry Bush"), (4, "Chick"), (8, "Little Dog")]
        ],
        "V.QJ.ClosePage()",
    )
    yield (
        "shader",
        "Shader studio modes",
        [
            (
                mode.capitalize(),
                (
                    'V.QShader=V.qaModule("Shaders/ShaderSettingsPage","Game.Shaders.ShaderSettingsPage"); V.QShader.Show(); '
                    if mode == "easy"
                    else ""
                )
                + f'V.QShader.Mode("{mode}"); return V.QShader.IsVisible() and V.QShader.mode=="{mode}"',
            )
            for mode in ("easy", "creative", "pro")
        ],
        "V.QShader.Hide()",
    )
    yield (
        "menus",
        "Editor menu commands",
        [
            (
                label,
                (
                    'V.QM=V.qaModule("Areas/DesktopMenu","Creator.Game.Desktop.DesktopMenu"); V.QM.Init(); '
                    if key == "file"
                    else ""
                )
                + f'V.QM.OpenV2Popup("{key}",{x},35); return V.QM.IsPopupOpen() and V.QM.activePopupName=="{key}"',
            )
            for key, x, label in [
                ("file", 100, "File operations"),
                ("edit", 180, "Edit operations"),
                ("window", 250, "Workspace windows"),
            ]
        ],
        "V.QM.CloseV2Popup()",
    )
    yield (
        "movie",
        "Movie controller and timeline",
        [
            (
                "Simple timeline",
                """V.QB:SetBlock(V.QX+1,V.QY,V.QZ,228,0,3); local e=V.QE.GetBlockEntity(V.QX+1,V.QY,V.QZ); local clip=e:GetMovieClip()
        if not clip:GetCamera() then e:CreateCamera() end; clip:CreateNPC()
        V.QMC=V.qaModule("Movie/MovieClipController","Game.Movie.MovieClipController"); V.QTL=V.qaModule("Movie/MovieClipTimeLine","Game.Movie.MovieClipTimeLine")
        V.QTL.SetEditorMode("simple",false); MyCompany.Aries.Game.Movie.MovieManager:SetActiveMovieClip(clip); V.QMC:ShowAllGUI(true,true); return V.QU.IsVisible("MovieClipTimeLine.V2")""",
            ),
            (
                "Professional timeline",
                'V.QTL.SetEditorMode("pro",false); return V.QU.IsVisible("MovieClipTimeLine.V2")',
            ),
            (
                "Clip transforms",
                'V.QMC.ShowGlobalConfigPage(true); return V.QU.IsVisible("MovieClipGlobalConfig.ShowPage.V2")',
            ),
        ],
        "V.QMC.ShowGlobalConfigPage(false); V.QMC:ShowAllGUI(false)",
    )


def capture(client, folder, steps, ffmpeg):
    frames = []
    images = []

    def frame():
        with Image.open(BytesIO(client.take_screenshot_bytes())) as img:
            return img.convert("RGB")

    def sample(seconds):
        stop = time.monotonic() + seconds
        while time.monotonic() < stop:
            start = time.monotonic()
            frames.append(frame())
            time.sleep(max(0, 0.25 - (time.monotonic() - start)))

    sample(0.75)
    for index, (label, action) in enumerate(steps, 1):
        if client.run_npl(STATE + action) is not True:
            raise RuntimeError("Checkpoint readback failed: " + label)
        sample(2.25)
        path = folder / f"{index}.webp"
        frames[-1].save(path, quality=89)
        images.append({"label": label, "file": str(path)})
    path = folder / "workflow.mp4"
    w, h = frames[0].size
    with subprocess.Popen(
        [
            ffmpeg,
            "-loglevel",
            "error",
            "-y",
            "-f",
            "rawvideo",
            "-pix_fmt",
            "rgb24",
            "-s",
            f"{w}x{h}",
            "-r",
            "4",
            "-i",
            "-",
            "-c:v",
            "libx264",
            "-threads",
            "2",
            "-pix_fmt",
            "yuv420p",
            "-movflags",
            "+faststart",
            str(path),
        ],
        stdin=subprocess.PIPE,
    ) as proc:
        for image in frames:
            proc.stdin.write(image.tobytes())
        proc.stdin.close()
        if proc.wait():
            raise RuntimeError("Video encoding failed")
    return images, str(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--only", nargs="+", help="Capture selected workflow IDs")
    args = parser.parse_args()
    known = {key for key, *_ in cases()}
    unknown = set(args.only or []) - known
    if unknown:
        parser.error(f"Unknown workflows: {sorted(unknown)}")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    (QA / "diagnostics").mkdir(parents=True, exist_ok=True)
    stage = Path(tempfile.mkdtemp(dir=QA / "diagnostics", prefix="visual-"))
    world = (ROOT / "../ParaEngine/paraworld").resolve()
    ffmpeg = shutil.which("ffmpeg") or str(QA / "tools/ffmpeg")
    client = ParacraftClient.launch_macos_qa(
        world, ROOT, stage, find_free_port(), "en", "metal"
    )
    results = []
    try:
        if client.run_npl(STATE + INIT) is not True:
            raise RuntimeError("Visual capture initialization failed")
        time.sleep(3)
        for key, title, steps, cleanup in cases():
            if args.only and key not in args.only:
                continue
            folder = out / key
            folder.mkdir()
            row = {"id": key, "title": title}
            try:
                row["images"], row["video"] = capture(client, folder, steps, ffmpeg)
            except Exception as error:
                row["error"] = str(error)
            finally:
                if cleanup:
                    try:
                        client.run_npl(STATE + cleanup)
                    except RuntimeError as error:
                        row["cleanup_error"] = str(error)
            results.append(row)
            (out / "capture.json").write_text(json.dumps(results, indent=2))
            print(key, row.get("error", "captured"), flush=True)
    finally:
        client.close()
    if any("error" in row or "cleanup_error" in row for row in results):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
