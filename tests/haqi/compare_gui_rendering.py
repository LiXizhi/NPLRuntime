"""Compare the offline GUI batching fixture on two local engine builds."""

import argparse
from pathlib import Path

from PIL import Image, ImageChops
from playwright.sync_api import sync_playwright


def settled_frame(page, path):
    previous = None
    for _ in range(10):
        page.wait_for_timeout(500)
        page.screenshot(path=str(path))
        with Image.open(path) as screenshot:
            current = screenshot.convert("RGB")
        if previous is not None and not ImageChops.difference(current, previous).getbbox():
            # The overlapping HUD tiles have green interiors and red edges.
            tiles = current.crop((12, 20, 387, 130))
            colors = tiles.getcolors(tiles.width * tiles.height)
            green = any(g > 2 * r and g > 2 * b for _, (r, g, b) in colors)
            red = any(r > 2 * g and r > 2 * b for _, (r, g, b) in colors)
            if green and red:
                return current
        previous = current
    raise RuntimeError(f"Fixture failed to render a stable, textured frame. See {path}")


SIZES = [(1100, 720), (800, 600), (1100, 720)]


def capture(browser, url, output, label, measure_gl_calls):
    context = browser.new_context(viewport={"width": SIZES[0][0], "height": SIZES[0][1]},
                                  service_workers="block")
    try:
        page = context.new_page()
        errors = []
        page.on("pageerror", lambda error: errors.append(str(error)))
        page.goto(url)
        page.wait_for_function("""() => {
            try { return FS.readFile('/log.txt', {encoding:'utf8'}).includes('GUI_BATCH_SCENE_READY') }
            catch { return false }
        }""", timeout=90000)
        page.wait_for_timeout(2000)
        frames = []
        for index, (width, height) in enumerate(SIZES):
            page.set_viewport_size({"width": width, "height": height})
            frames.append(settled_frame(page, output / f"{label}-{index}.png"))
            gl_error = page.evaluate("document.querySelector('#canvas').getContext('webgl2').getError()")
            if errors or gl_error:
                raise RuntimeError(f"{label} at {width} × {height}: {errors}, WebGL error {gl_error}")
        stats = None
        if measure_gl_calls:
            probe = Path(__file__).with_name("measure_gui_draws.js").read_text(encoding="utf-8")
            stats = page.evaluate(probe)
        return frames, stats
    finally:
        context.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline_url", help="URL printed by launch_haqi.py --test-gui-batching")
    parser.add_argument("candidate_url", help="URL for the same fixture using the candidate engine")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--check-attrib-reduction", action="store_true",
                        help="Compare against a pre-cache baseline and require fewer attribute submissions per frame")
    parser.add_argument("--check-bind-reduction", action="store_true",
                        help="Require fewer array buffer binds per frame with the same draws")
    args = parser.parse_args()
    measure_gl_calls = args.check_attrib_reduction or args.check_bind_reduction
    args.output.mkdir(parents=True, exist_ok=True)
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel="chrome")
        baseline, old_stats = capture(browser, args.baseline_url, args.output, "baseline", measure_gl_calls)
        candidate, new_stats = capture(browser, args.candidate_url, args.output, "candidate", measure_gl_calls)
        for index, (before, after) in enumerate(zip(baseline, candidate)):
            diff = ImageChops.difference(before, after)
            if diff.getbbox():
                diff.save(args.output / f"difference-{index}.png")
                pixels = sum(color != (0, 0, 0) for color in diff.getdata())
                raise SystemExit(f"State {index}: {pixels} differing RGB pixels. See {args.output}")
            print(f"PASS state {index}: {before.width} × {before.height} identical RGB pixels ({browser.version})")

        if measure_gl_calls:
            for counter in ("guiDraws", "otherDraws", "multiTextureDraws"):
                if old_stats[counter]["median"] != new_stats[counter]["median"]:
                    raise SystemExit(f"Changed draw count for {counter}: {old_stats[counter]} to {new_stats[counter]}")
        if args.check_attrib_reduction:
            old_calls = old_stats["vertexAttribPointers"]["median"]
            new_calls = new_stats["vertexAttribPointers"]["median"]
            if not 0 < new_calls < old_calls:
                raise SystemExit(f"Expected fewer vertex attribute submissions per frame: {old_calls} to {new_calls}")
            print(f"PASS: {old_calls} to {new_calls} vertex attribute submissions per frame, median of 120 frames")

        if args.check_bind_reduction:
            before = old_stats["arrayBufferBinds"]["median"]
            after = new_stats["arrayBufferBinds"]["median"]
            if not 0 < after < before:
                raise SystemExit(f"Expected fewer array buffer binds per frame: {before} to {after}")
            print(f"PASS: {before} to {after} array buffer binds per frame, median of 120 frames")


if __name__ == "__main__":
    main()
