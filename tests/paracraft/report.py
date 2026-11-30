#!/usr/bin/env python3
"""Generate a portable QA report from a Paracraft CUA run."""
import argparse
import base64
from collections import Counter
from html import escape
from io import BytesIO
import json
from pathlib import Path
import re
from statistics import median
import subprocess

from PIL import Image


GROUPS = {
    "onboarding": "Welcome and offline entry",
    "creation": "World creation and minimap",
    "catalog": "Building and inventory",
    "settings": "Settings and environment",
    "persistence": "Local save and reopen",
}

TABS = {
    "build": (2067, 444), "build-hotbar": (2067, 444), "movie-palette": (2200, 444),
    "code-palette": (2330, 444), "bag": (2460, 444), "logic-palette": (2065, 504),
    "decor-palette": (2200, 504), "tools-palette": (2330, 504), "templates": (2460, 504),
}

FOLLOW_UP = [
    ("World editing and input", "Place a distinct block, break it, undo and redo, then save and reopen with the block visible. Repeat with mouse and trackpad. Check movement, jump, camera, flight and edit/play modes."),
    ("Code and command blocks", "Place one code block and one command block. Run a script that visibly moves an actor and a command that visibly changes time. Verify stop, error feedback and saved source."),
    ("Movie, animation and sound", "Add an actor, camera keyframes and an audio cue. Play, scrub and reopen the timeline. Capture short video for motion and verify audio through the selected device."),
    ("Assets and world management", "Search by block ID and name. Import a known model/texture and place it. Verify a texture pack, template save/reuse, rename and Save As. Export a world, import it and verify content."),
    ("World simulation and physics", "Use a seeded terrain fixture. Exercise weather transition, lighting/time, wildlife, doors, rails, redstone/pistons, collision and vehicle or rigid-body movement."),
    ("Account, cloud and multiplayer", "Use dedicated QA accounts and a private fixture. Check register/sign-in/recovery, project discovery, publish/update/reopen, invitation or join, and two-client change visibility. Verify offline and reconnect behavior."),
    ("Platforms and packaging", "Run the core journey on each shipping platform and renderer. Check installer/update, start from OS or URL, macOS Metal/OpenGL, Windows backend, WebGL2 local storage and mobile touch/resume."),
    ("Accessibility and localization", "Check keyboard focus, CJK IME, small windows, UI scaling and all supported languages. Verify text and clipping at narrow layouts."),
]


def matches(expected, lines):
    if expected.startswith("/") and expected.endswith("/i"):
        return any(re.search(expected[1:-2], line, re.I) for line in lines)
    normalized = re.sub(r"\s+", " ", " ".join(lines)).casefold()
    return expected.casefold() in normalized


def visual_check(case, image):
    if case in TABS:
        x, y = TABS[case]
        patch = image.crop((x - 47, y - 17, x - 24, y + 17))
        gold = sum(r > 150 and 75 < g < 205 and r > g + 22 and b < 100
                   for r, g, b in patch.getdata())
        if gold < 120:
            return "Fail", "The requested inventory tab did not show its selected color."
    if case == "build-hotbar":
        patch = image.crop((831, 1420, 873, 1466))
        light = sum(r > 155 and g > 145 and b > 125 and abs(r - b) < 65
                    for r, g, b in patch.getdata())
        if light < 350:
            return "Fail", "The first hotbar slot did not contain the expected light-colored block."
    if case == "place-block":
        return "Review", "Verify a new block beside the avatar. A visible camera change alone does not establish placement."
    return "", ""


def inline_webp(image):
    image.thumbnail((1920, 1128), Image.Resampling.LANCZOS)
    output = BytesIO()
    image.save(output, "WEBP", quality=88, method=4)
    return base64.b64encode(output.getvalue()).decode("ascii")


def node_plan():
    source = Path(__file__).with_name("smoke.mjs").resolve().as_uri()
    code = f"import {{ batches }} from {json.dumps(source)}; console.log(JSON.stringify(batches));"
    return json.loads(subprocess.check_output(["node", "--input-type=module", "-e", code]))


def collect(run, ocr, review):
    plan = node_plan()
    captures = sorted((run / "screens").glob("*.capture"))
    recognized = {}
    if captures:
        output = subprocess.check_output([str(ocr.resolve()), *map(str, captures)], text=True)
        ocr_lines = output.splitlines()
        if len(ocr_lines) != len(captures):
            raise RuntimeError("OCR did not return one result per capture")
        recognized = dict(zip((path.stem for path in captures), map(json.loads, ocr_lines)))
    rows = []
    for batch, cases in plan.items():
        for case, actions, expected, *window in cases:
            record_path = run / "screens" / (case + ".json")
            image_path = run / "screens" / (case + ".capture")
            record = json.loads(record_path.read_text()) if record_path.exists() else {}
            result, note, evidence = "Pending", "No recorded checkpoint.", ""
            if image_path.exists():
                with Image.open(image_path) as source:
                    image = source.convert("RGB")
                result, note = visual_check(case, image)
                evidence = inline_webp(image)
                missing = [pattern for pattern in expected if not matches(pattern, recognized.get(case, []))]
                if not result:
                    result, note = "Pass", "Expected window, text or selected state observed."
                if missing:
                    result, note = "Review", "OCR did not confirm " + ", ".join(missing) + "."
            if record.get("error"):
                result, note = "Error", record["error"]
            if case in review and result not in ("Pending", "Error"):
                result, note = review[case]["status"], review[case]["note"]
            rows.append(dict(batch=batch, case=case, actions=len(actions), expected=expected or window,
                             seconds=record.get("seconds"), result=result, note=note, evidence=evidence))
    return rows


STYLE = """
:root{color-scheme:light;--ink:#17293a;--muted:#43576b;--line:#d5e0ea;--paper:#fff;--bg:#eef4f8;--blue:#17427c}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.55 system-ui,sans-serif}
main{max-width:1160px;margin:auto;padding:32px 22px 64px}header,section{background:var(--paper);border:1px solid var(--line);border-radius:14px;padding:24px;margin:0 0 20px}
header{background:#132c47;color:#fff;padding:34px}h1{font-size:clamp(2rem,5vw,3.3rem);line-height:1.1;margin:.25em 0}h2{margin:0 0 .5em}h3{margin:.2em 0}
nav{display:flex;flex-wrap:wrap;gap:.5em 1.2em;margin:0 0 20px}a{color:var(--blue)}header a{color:#cae2ff}
p{margin:.55em 0 1em}dl{display:flex;flex-wrap:wrap;gap:14px 30px}dl div{min-width:105px}dt{font-size:.84rem}dd{margin:0;font-size:1.5rem;font-weight:650}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,310px),1fr));gap:16px}
article{border:1px solid var(--line);border-radius:10px;padding:13px;min-width:0}article p{font-size:.92rem;margin:.3em 0}
img{display:block;width:100%;height:auto;border-radius:6px;margin:.6em 0;background:var(--bg);cursor:zoom-in}
img:focus-visible{outline:3px solid var(--blue)}button{background:none;border:0;padding:0;width:100%}dialog{max-width:95vw;width:min(95vw,1680px);padding:10px;border:0;border-radius:10px}dialog img{cursor:default;margin:0}dialog::backdrop{background:#122438dc}
.pill{font-size:.78rem;font-weight:700;padding:2px 7px;border-radius:6px;background:#ecf1f5}.pass{background:#d5f1df;color:#194c31}.fail,.error{background:#ffe1dc;color:#7d2d22}.review{background:#fff0c8;color:#6d4c08}
small,.muted{color:var(--muted)}code{font-size:.85em;overflow-wrap:anywhere}
"""


def render_card(row):
    case = escape(row["case"].replace("-", " ").capitalize())
    result = escape(row["result"])
    seconds = row["seconds"]
    timing = f" · {seconds:.2f} s" if seconds is not None else ""
    image = row["evidence"]
    media = (f'<button type="button" class="zoom" aria-label="Enlarge {case}">'
             f'<img loading="lazy" src="data:image/webp;base64,{image}" alt="{case} in Paracraft"></button>') if image else ""
    expected = escape(" · ".join(row["expected"]))
    expectation = f"<p><small>Expected {expected}</small></p>" if expected else ""
    return (f'<article id="{escape(row["case"])}"><h3>{case}</h3>'
            f'<span class="pill {result.lower()}">{result}</span><small>{timing}</small>{media}'
            f'<p>{escape(row["note"])}</p>{expectation}</article>')


def render(args, rows):
    counts = Counter(row["result"] for row in rows)
    duration = sum(row["seconds"] or 0 for row in rows)
    started = (args.run / "started").read_text().strip()
    engine = (args.run / "engine-revision").read_text().strip()[:12]
    scripts = (args.run / "scripts-revision").read_text().strip()[:12]
    console = (args.run / "profile" / "log.txt").read_text(errors="replace")
    renderer = re.search(r"initialized backend: ([^,\n]+)", console)
    renderer = escape(renderer[1]) if renderer else "renderer unverified"
    asset_root = re.search(r"ParaEngine Root Dir is ([^\n]+)", console)
    asset_note = (f" Runtime asset fallback <code>{escape(asset_root[1].strip())}</code>."
                  if asset_root else "")
    navigation = "".join(f'<a href="#{key}">{title}</a>' for key, title in GROUPS.items())
    batches = "".join(
        f'<section id="{key}"><h2>{title}</h2><div class="grid">' +
        "".join(render_card(row) for row in rows if row["batch"] == key) + "</div></section>"
        for key, title in GROUPS.items()
    )
    benchmark = "No timing comparison supplied."
    if args.benchmark:
        samples = json.loads(args.benchmark.read_text())
        old = [x["seconds"] for x in samples if x["mode"] == "separate"]
        new = [x["seconds"] for x in samples if x["mode"] == "combined"]
        before, after = median(old), median(new)
        benchmark = (f"Median capture overhead fell from <strong>{before:.2f} s</strong> to "
                     f"<strong>{after:.2f} s</strong> ({(1 - after / before) * 100:.0f}% faster), "
                     f"over {len(old)} separate and {len(new)} combined observations in the rehearsal session. "
                     "This measures the computer-use capture path, including its settling and transport time.")
    native = "No CTest result supplied."
    if args.ctest_log:
        log = args.ctest_log.read_text()
        summary = re.search(r"\d+% tests passed, \d+ tests failed out of \d+", log)
        wall = re.search(r"Total Test time \(real\) =\s*([\d.]+) sec", log)
        native = escape(summary[0]) if summary else "CTest completed without a parsed summary."
        if wall:
            native += f" in {wall[1]} s."
    follow_up = "".join(f"<li><strong>{title}</strong> — {escape(text)}</li>" for title, text in FOLLOW_UP)
    metrics = "".join(f"<div><dt>{escape(label)}</dt><dd>{value}</dd></div>"
                      for label, value in [("Pass", counts["Pass"]), ("Fail", counts["Fail"]),
                         ("Review / error / pending", len(rows) - counts["Pass"] - counts["Fail"]),
                         ("Recorded checkpoint time", f"{duration:.1f} s")])
    return f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Paracraft release QA</title><style>{STYLE}</style></head>
<body><main><header><h1>Paracraft release QA</h1><p>Final macOS black-box smoke run · {renderer} · {escape(started)}</p>
<p>Canonical macOS app staged under a dedicated bundle ID with a fresh writable profile. Engine checkout <code>{engine}</code> · ParaWorld checkout <code>{scripts}</code>. Revisions identify the checkout bases.{asset_note} Installer, updater and authenticated services are outside this run.</p>
<dl>{metrics}</dl></header>
<nav aria-label="Report sections">{navigation}<a href="#timing">Timing</a><a href="#coverage">Coverage</a></nav>
<section><h2>Release decision</h2><p>The local creation, save and reopen journey is recorded below. A release decision still needs verified block editing and the remaining platform and service checks.</p>
<p>Images are WebP captures from this final profile. Select an image to enlarge it. Times include the input, accessibility observation and screenshot capture for each checkpoint. They exclude tool-call gaps, initial launch and offline OCR.</p></section>
{batches}
<section id="timing"><h2>Smoke-suite timing</h2><p>{benchmark}</p>
<p>The replay reuses one disposable world across inventory, settings and persistence. Capture both state and image in one call and split execution only at checkpoint boundaries. Keep the full evidence route for release candidates.</p></section>
<section id="coverage"><h2>Coverage and release checks</h2><p>Native regression suite — {native} The CTest run exercises engine subsystems and the shader verification suite. Instrumented line and branch coverage was unmeasured.</p>
<p>Group each shipping platform's high-priority user journeys by required outcome. Record a separate instrumented C++ result and Lua coverage for the corresponding suites. Record build revision, renderer, profile and fixture for every run.</p><ul>{follow_up}</ul></section>
<dialog id="image-view"><form method="dialog"><button aria-label="Close screenshot">Close</button></form><img alt=""></dialog>
<script>
const viewer=document.querySelector('#image-view');
document.querySelectorAll('.zoom').forEach(button=>button.addEventListener('click',()=>{{
 const source=button.querySelector('img'), target=viewer.querySelector('img');
 target.src=source.src; target.alt=source.alt; viewer.showModal();
}}));
</script></main></body></html>"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--ocr", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--benchmark", type=Path)
    parser.add_argument("--ctest-log", type=Path)
    parser.add_argument("--gate", action="store_true", help="Exit nonzero if any checkpoint needs attention")
    parser.add_argument("--review", type=Path, help="Manual screenshot outcomes keyed by case ID")
    args = parser.parse_args()
    review = json.loads(args.review.read_text()) if args.review else {}
    if any(row.get("status") not in ("Pass", "Fail", "Review") for row in review.values()):
        parser.error("Review status must be Pass, Fail, or Review")
    rows = collect(args.run, args.ocr, review)
    unknown = set(review) - {row["case"] for row in rows}
    if unknown:
        parser.error("Unknown review case: " + ", ".join(sorted(unknown)))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(render(args, rows), encoding="utf-8")
    print(dict(Counter(row["result"] for row in rows)))
    for row in rows:
        if row["result"] != "Pass":
            print(f'{row["case"]}: {row["result"]} — {row["note"]}')
    if args.gate and any(row["result"] != "Pass" for row in rows):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
