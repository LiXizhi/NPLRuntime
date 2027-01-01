"""Capture Three.js at fixed steps and compare the readable and instanced images."""
import argparse
from io import BytesIO
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from PIL import Image, ImageChops, ImageStat
from playwright.sync_api import sync_playwright

from benchmark import VIEW, browser

# Drive the same callback as index.html with deterministic elapsed time.
CLOCK = """
let nextFrame;
let now = 0;
performance.now=()=>now;
window.requestAnimationFrame=fn=>{nextFrame=fn; return 1};
window.advance = ms=>{now=ms; nextFrame(ms)};
window.hasFrame = ()=>typeof nextFrame==="function";
"""


def run(out, url):
    with sync_playwright() as pw, browser(pw, "paced") as b, TemporaryDirectory() as tmp:
        ref=None
        for plain in (True, False):
            page=b.new_page(viewport=VIEW)
            page.add_init_script(CLOCK)
            page.goto(url+"/tests/scene3d/?birds=12"+("&plain" if plain else ""))
            page.wait_for_function("window.hasFrame()",polling=50)
            page.evaluate("advance(0)")
            data=page.screenshot()
            image=Image.open(BytesIO(data)).convert("RGB")
            (out/("readable.png" if plain else "instanced.png")).write_bytes(data)
            if plain:
                ref=image
                page.close()
                continue
            diff=ImageStat.Stat(ImageChops.difference(ref,image)).mean
            print("Mean absolute RGB error", diff, flush=True)
            if max(diff)>1:
                raise ValueError("Instancing changed the visible scene")
            for i in range(96):
                if i==12:
                    page.mouse.click(640,405)
                if i==64:
                    page.mouse.click(640,330)
                page.evaluate("ms=>advance(ms)",1000*i/24)
                page.screenshot(path=str(Path(tmp)/f"{i:04d}.png"))
            page.close()
        subprocess.run(["ffmpeg","-v","error","-framerate","24","-i",str(Path(tmp)/"%04d.png"),
                        "-c:v","libx264","-crf","18","-pix_fmt","yuv420p","-movflags","+faststart",
                        str(out/"three.mp4")],check=True)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out",type=Path,required=True)
    parser.add_argument("--reference",default="http://127.0.0.1:18319")
    args=parser.parse_args()
    args.out.mkdir(parents=True)
    run(args.out,args.reference)
