"""Compare the dressed avatar in two offline Haqi realms launched with --pose-fixture."""
import argparse
import base64
from pathlib import Path

from PIL import Image, ImageChops
from playwright.sync_api import sync_playwright


POSES = [(0, 150), (4, 250), (4, 17), (0, 150)]


def capture(browser, url, output, label, town_view=False):
    context = browser.new_context(viewport={"width": 1100, "height": 720}, service_workers="block")
    try:
        page = context.new_page()
        page.goto(url)
        page.get_by_role("button", name="使用测试角色登录哈奇镇").click()
        page.wait_for_function("""() => {try {return FS.readFile('/log.txt',{encoding:'utf8'}).includes('guests=36')}
                                         catch {return false}}""", timeout=90000)
        page.wait_for_timeout(3500)
        frames = []
        for index, (anim, frame) in enumerate(POSES):
            request = f"{index} {anim} {frame}"
            page.evaluate("(v) => FS.writeFile('temp/pose-request.txt', v)", request)
            page.wait_for_function("""v => {try {return FS.readFile('temp/pose-result.txt',{encoding:'utf8'}) === v}
                                             catch {return false}}""", arg=request, timeout=10000)
            data = page.evaluate("""() => {
                const bytes=FS.readFile('temp/pose-review.png');
                let s='';
                for(const byte of bytes) s+=String.fromCharCode(byte);
                return btoa(s);
            }""")
            path = output / f"{label}-{index}.png"
            path.write_bytes(base64.b64decode(data))
            with Image.open(path) as image:
                frames.append(image.convert("RGB"))
        if ImageChops.difference(frames[0], frames[3]).getbbox():
            raise AssertionError(f"{label}: returning to the idle pose changed pixels")
        for left, right in [(0, 1), (1, 2)]:
            if not ImageChops.difference(frames[left], frames[right]).getbbox():
                raise AssertionError(f"{label}: distinct poses {left} and {right} rendered identically")
        if town_view:
            page.evaluate("FS.writeFile('temp/pose-request.txt', 'town')")
            page.wait_for_function("""() => FS.readFile('temp/pose-result.txt',{encoding:'utf8'}).startsWith('town 36 ')""",
                                   timeout=10000)
            town_state = page.evaluate("FS.readFile('temp/pose-result.txt',{encoding:'utf8'})")
            (output / f"{label}-camera.txt").write_text(town_state)
            for index in range(2):
                page.wait_for_timeout(500)
                page.screenshot(path=str(output / f"{label}-town-{index}.png"))
        return frames
    finally:
        context.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline_url")
    parser.add_argument("candidate_url")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--town-view", action="store_true", help="Also compare the plaza at the spawn camera with all 36 guests and the player at a fixed pose")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(channel="chrome")
        baseline = capture(browser, args.baseline_url, args.output, "baseline", args.town_view)
        candidate = capture(browser, args.candidate_url, args.output, "candidate", args.town_view)
        failed = False
        for i, (before, after) in enumerate(zip(baseline, candidate)):
            diff = ImageChops.difference(before, after)
            count = sum(pixel != (0, 0, 0) for pixel in diff.getdata())
            print(f"Pose {POSES[i]}: {count} differing pixels out of {before.width * before.height}")
            if count:
                diff.save(args.output / f"difference-{i}.png")
                failed = True
        if args.town_view:
            base_state = (args.output / "baseline-camera.txt").read_text()
            candidate_state = (args.output / "candidate-camera.txt").read_text()
            print(f"Town camera and guests: baseline={base_state}, candidate={candidate_state}")
            if base_state != candidate_state:
                raise AssertionError("Different plaza camera or guest count")
            # World effects and HUD elements can animate independently of character poses.
            for a, b in [("baseline-town-0", "candidate-town-0"),
                         ("baseline-town-0", "baseline-town-1"),
                         ("candidate-town-0", "candidate-town-1")]:
                with Image.open(args.output / f"{a}.png") as img_a, Image.open(args.output / f"{b}.png") as img_b:
                    difference = ImageChops.difference(img_a.convert("RGB"), img_b.convert("RGB"))
                    count = sum(pixel != (0, 0, 0) for pixel in difference.getdata())
                    print(f"Town {a} vs {b}: {count} differing pixels out of {difference.width * difference.height}")
                    if count:
                        difference.save(args.output / f"{a}-vs-{b}.png")
                    if a == "baseline-town-0" and b == "candidate-town-0":
                        # This spawn camera places the player and nearby guests in the lower two thirds.
                        near = difference.crop((0, difference.height // 3, difference.width, difference.height))
                        changed = sum(pixel != (0, 0, 0) for pixel in near.getdata())
                        maximum = max(high for _, high in near.getextrema())
                        print(f"Town foreground: {changed} differing pixels out of {near.width * near.height}, "
                              f"maximum channel difference {maximum}")
        if failed:
            raise SystemExit(1)


if __name__ == "__main__":
    main()
