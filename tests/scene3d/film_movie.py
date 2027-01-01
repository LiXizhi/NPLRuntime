"""Record an animated Film 9 camera path on macOS. Never run during timings."""
import argparse
import math
import subprocess
import time
from pathlib import Path

from PIL import Image
from benchmark import ROOT, FILM_VIEW, SETUP, STATE, ParacraftClient, match_backing_size

FPS = 24
SHOTS = [(12, 6), (100, 5), (1000, 6)]
SIZE = (FILM_VIEW["width"], FILM_VIEW["height"])


def camera(count, t):
    # Ease through the center, keeping the near row clear of the two pillars.
    sweep = -math.cos(t*math.pi)
    if count == 12:
        return 8.55 - .78*sweep, .229 - .057*sweep, .098*sweep, .786
    if count == 100:
        return 9.6 - .9*math.sin(t*math.pi), .63 - .20*sweep, -.116*sweep, .77
    return 8.8 + 1.4*sweep, .68 + .36*sweep, .19*sweep, .732 + .058*sweep


def record(client, out, preview):
    def npl(code):
        return client.run_npl(code, timeout=120)

    match_backing_size(npl, *SIZE)
    assert npl(SETUP.replace('FPS",true', 'FPS",false')) >= 39
    npl('NPL.load("(gl)script/test/Scene3DLanterns.lua") return true')
    path = out/"profile/film.png"
    for count, seconds in SHOTS:
        frames = seconds*FPS
        npl(f"""
            if Scene3DCourtyard.scene then Scene3DCourtyard.scene:dispose() end
            Scene3DCourtyard.scene=Scene3DLanterns.start(9,{count},{count}):pause(true)
            return true""")
        time.sleep(1.5)
        state = npl(STATE)
        assert state['preset'] == 9 and state['backing'] == list(SIZE), state
        assert all(state[k] for k in ('film','indirect','volume','temporal','compactBloom')), state
        print(count, state['stats'], flush=True)
        clip = out/f"{count}.mp4"
        label = f"{count:,} birds"
        if not preview:
            encoder = subprocess.Popen([
                "ffmpeg","-loglevel","error","-y","-f","image2pipe","-framerate",str(FPS),"-i","-",
                "-vf", "drawtext=fontfile=/System/Library/Fonts/HelveticaNeue.ttc:"
                       f"text='{label}':fontsize=29:fontcolor=white:x=54:y=h-67:"
                       "box=1:boxcolor=black@0.48:boxborderw=13:"
                       "alpha='min(1,max(0,(2.15-t)*2.5))'",
                "-c:v","libx264","-preset","veryfast","-crf","15","-pix_fmt","yuv420p",
                "-movflags","+faststart",str(clip)],stdin=subprocess.PIPE)
        try:
            for i in ([0,frames//2,frames-1] if preview else range(frames)):
                dist, pitch, yaw, fov = camera(count, i/(frames-1))
                tap = 's.hero:send("tap")' if count == 12 and i in (38,94) else ""
                npl(f"""local s=Scene3DCourtyard.scene
                    {tap}
                    s:step(1/{FPS})
                    ParaCamera.GetAttributeObject():SetField("FieldOfView",{fov})
                    ParaCamera.SetEyePos({dist},{pitch},math.pi/2+({yaw}))
                    return true""")
                # Capture on a subsequent tick, after the view and poses are committed.
                time.sleep(.36 if preview or i == 0 else .045)
                assert npl('return ParaMovie.TakeScreenShot("film.png")')
                if i == 0:
                    with Image.open(path) as image:
                        assert image.size == SIZE, image.size
                data = path.read_bytes()
                if preview or i == frames//2:
                    (out/f"{count}-{i}.png").write_bytes(data)
                if not preview:
                    encoder.stdin.write(data)
        finally:
            if not preview:
                encoder.stdin.close()
                if encoder.wait():
                    raise RuntimeError(f"failed to encode {count}")
    if not preview:
        (out/"playlist.txt").write_text("".join(f"file '{count}.mp4'\n" for count, _ in SHOTS))
        subprocess.run(["ffmpeg","-loglevel","error","-y","-f","concat","-i",str(out/"playlist.txt"),
                        "-c","copy","-movflags","+faststart",str(out/"Lanterns-Film-9.mp4")],check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scripts",type=Path,default=ROOT.parent/"ParaEngine/paraworld")
    parser.add_argument("--port",type=int,default=18316)
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--preview",action="store_true")
    args = parser.parse_args()
    folder = args.out.resolve()
    folder.mkdir(parents=True)
    game = ParacraftClient.launch_macos_qa(args.scripts.resolve(),ROOT,folder,args.port,"en","metal")
    try:
        record(game,folder,args.preview)
    finally:
        game.close()
